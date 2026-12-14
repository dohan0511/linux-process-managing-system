
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/semaphore.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>

#define DEVICE_NAME "rotary"

#define GPIO_BASE 512

#define GPIO_CLK (GPIO_BASE + 5)
#define GPIO_DT  (GPIO_BASE + 6)
#define GPIO_SW  (GPIO_BASE + 13)

#define SW_DEBOUNCE_MS 20
#define ROTARY_STEPS_PER_DETENT 4
#define EVENT_QUEUE_SIZE 32

#define ROTARY_EVENT_CW  1
#define ROTARY_EVENT_CCW 2
#define ROTARY_EVENT_SW  3

static int rotary_major;
static struct device *rotary_device;
static struct class *rotary_class;

/* GPIO descriptor */
static struct gpio_desc *clk_desc;
static struct gpio_desc *dt_desc;
static struct gpio_desc *sw_desc;

/* GPIO별 IRQ 번호 */
static int clk_irq = -1;
static int dt_irq = -1;
static int sw_irq = -1;

static int clk_irq_cookie;
static int dt_irq_cookie;
static int sw_irq_cookie;

/* 이벤트 큐 보호 */
static DEFINE_SPINLOCK(event_lock);

/* 회전 상태 변수 보호 */
static DEFINE_SPINLOCK(rotation_lock);

static struct semaphore event_semaphore;
static unsigned char event_queue[EVENT_QUEUE_SIZE];

static unsigned int event_head;
static unsigned int event_tail;
static unsigned int event_count;

static unsigned int previous_state;
static int rotary_position;
static unsigned long last_switch_event;

/* 기존 쿼드러처 상태 전이 테이블 */
static const signed char transition_table[16] = {
     0, -1,  1,  0,
     1,  0,  0, -1,
    -1,  0,  0,  1,
     0,  1, -1,  0,
};

static void queue_event(unsigned char event)
{
    unsigned long flags;
    bool queued = false;

    spin_lock_irqsave(&event_lock, flags);

    if (event_count < EVENT_QUEUE_SIZE) {
        event_queue[event_tail] = event;
        event_tail = (event_tail + 1) % EVENT_QUEUE_SIZE;
        event_count++;
        queued = true;
    }

    spin_unlock_irqrestore(&event_lock, flags);

    if (queued)
        up(&event_semaphore);
    else
        pr_warn_ratelimited(
            "rotary: event queue full; dropping event\n");
}

static ssize_t rotary_read(struct file *file,
                           char __user *buffer,
                           size_t length,
                           loff_t *offset)
{
    unsigned char event;
    const char *message;
    size_t message_length;
    unsigned long flags;

    if (length < 4)
        return -EINVAL;

    /* 비차단 및 차단 읽기 처리 */
    if (file->f_flags & O_NONBLOCK) {
        if (down_trylock(&event_semaphore))
            return -EAGAIN;
    } else {
        if (down_interruptible(&event_semaphore))
            return -ERESTARTSYS;
    }

    /* 이벤트 큐에서 데이터 추출 */
    spin_lock_irqsave(&event_lock, flags);

    if (!event_count) {
        spin_unlock_irqrestore(&event_lock, flags);
        return -EIO;
    }

    event = event_queue[event_head];
    event_head = (event_head + 1) % EVENT_QUEUE_SIZE;
    event_count--;

    spin_unlock_irqrestore(&event_lock, flags);

    switch (event) {
    case ROTARY_EVENT_CW:
        message = "CW\n";
        break;

    case ROTARY_EVENT_CCW:
        message = "CCW\n";
        break;

    case ROTARY_EVENT_SW:
        message = "SW\n";
        break;

    default:
        return -EIO;
    }

    message_length = strlen(message);

    if (copy_to_user(buffer, message, message_length))
        return -EFAULT;

    return message_length;
}

static const struct file_operations rotary_fops = {
    .owner = THIS_MODULE,
    .read = rotary_read,
};

/* CLK 및 DT의 현재 상태 확인 */
static int read_rotary_state(void)
{
    int clk;
    int dt;

    clk = gpiod_get_value(clk_desc);
    if (clk < 0)
        return clk;

    dt = gpiod_get_value(dt_desc);
    if (dt < 0)
        return dt;

    return ((clk != 0) << 1) | (dt != 0);
}

/* CLK 및 DT 회전 인터럽트 처리 */
static irqreturn_t rotary_irq_handler(int irq, void *dev_id)
{
    unsigned long flags;
    unsigned int transition;
    int current_state;

    spin_lock_irqsave(&rotation_lock, flags);

    current_state = read_rotary_state();

    if (current_state < 0) {
        spin_unlock_irqrestore(&rotation_lock, flags);
        return IRQ_HANDLED;
    }

    transition = (previous_state << 2) | current_state;

    rotary_position += transition_table[transition];
    previous_state = current_state;

    /* 한 칸 회전 시 이벤트 생성 */
    if (rotary_position >= ROTARY_STEPS_PER_DETENT) {
        rotary_position = 0;
        queue_event(ROTARY_EVENT_CW);
    } else if (rotary_position <= -ROTARY_STEPS_PER_DETENT) {
        rotary_position = 0;
        queue_event(ROTARY_EVENT_CCW);
    }

    spin_unlock_irqrestore(&rotation_lock, flags);

    return IRQ_HANDLED;
}

/* Rotary 스위치 인터럽트 처리 */
static irqreturn_t switch_irq_handler(int irq, void *dev_id)
{
    if (time_after_eq(jiffies, last_switch_event +
                      msecs_to_jiffies(SW_DEBOUNCE_MS))) {

        last_switch_event = jiffies;

        queue_event(ROTARY_EVENT_SW);
    }

    return IRQ_HANDLED;
}

/* GPIO 확보 및 입력 모드 설정 */
static int setup_gpio(unsigned int gpio,
                      const char *name,
                      struct gpio_desc **desc)
{
    int ret;

    ret = gpio_request(gpio, name);
    if (ret)
        return ret;

    *desc = gpio_to_desc(gpio);

    if (!*desc) {
        gpio_free(gpio);
        return -ENODEV;
    }

    ret = gpiod_direction_input(*desc);

    if (ret) {
        gpio_free(gpio);
        return ret;
    }

    /* IRQ 핸들러에서 사용할 수 있는 GPIO인지 확인 */
    if (gpiod_cansleep(*desc)) {
        gpio_free(gpio);
        return -EINVAL;
    }

    return 0;
}

static int __init rotary_init(void)
{
    int ret;

    sema_init(&event_semaphore, 0);

    event_head = 0;
    event_tail = 0;
    event_count = 0;

    rotary_position = 0;

    last_switch_event =
        jiffies - msecs_to_jiffies(SW_DEBOUNCE_MS);

    /* GPIO 5, 6, 13 확보 */
    ret = setup_gpio(GPIO_CLK, "rotary_clk", &clk_desc);
    if (ret)
        return ret;

    ret = setup_gpio(GPIO_DT, "rotary_dt", &dt_desc);
    if (ret)
        goto err_gpio_clk;

    ret = setup_gpio(GPIO_SW, "rotary_sw", &sw_desc);
    if (ret)
        goto err_gpio_dt;

    /* 초기 회전 상태 저장 */
    ret = read_rotary_state();
    if (ret < 0)
        goto err_gpio_sw;

    previous_state = ret;

    /* GPIO별 IRQ 번호 획득 */
    clk_irq = gpiod_to_irq(clk_desc);
    if (clk_irq < 0) {
        ret = clk_irq;
        goto err_gpio_sw;
    }

    dt_irq = gpiod_to_irq(dt_desc);
    if (dt_irq < 0) {
        ret = dt_irq;
        goto err_gpio_sw;
    }

    sw_irq = gpiod_to_irq(sw_desc);
    if (sw_irq < 0) {
        ret = sw_irq;
        goto err_gpio_sw;
    }

    /* CLK 양쪽 에지 감지 */
    ret = request_irq(clk_irq,
                      rotary_irq_handler,
                      IRQF_TRIGGER_RISING |
                      IRQF_TRIGGER_FALLING,
                      "rotary_clk",
                      &clk_irq_cookie);

    if (ret)
        goto err_gpio_sw;

    /* DT 양쪽 에지 감지 */
    ret = request_irq(dt_irq,
                      rotary_irq_handler,
                      IRQF_TRIGGER_RISING |
                      IRQF_TRIGGER_FALLING,
                      "rotary_dt",
                      &dt_irq_cookie);

    if (ret)
        goto err_irq_clk;

    /* SW 하강 에지 감지 */
    ret = request_irq(sw_irq,
                      switch_irq_handler,
                      IRQF_TRIGGER_FALLING,
                      "rotary_sw",
                      &sw_irq_cookie);

    if (ret)
        goto err_irq_dt;

    /* 문자 장치 등록 */
    rotary_major = register_chrdev(0, DEVICE_NAME,
                                   &rotary_fops);

    if (rotary_major < 0) {
        ret = rotary_major;
        goto err_irq_sw;
    }

    rotary_class = class_create(DEVICE_NAME);

    if (IS_ERR(rotary_class)) {
        ret = PTR_ERR(rotary_class);
        goto err_chrdev;
    }

    rotary_device = device_create(
        rotary_class, NULL,
        MKDEV(rotary_major, 0),
        NULL, DEVICE_NAME);

    if (IS_ERR(rotary_device)) {
        ret = PTR_ERR(rotary_device);
        goto err_class;
    }

    pr_info("rotary: /dev/%s ready\n", DEVICE_NAME);

    pr_info("rotary: CLK IRQ=%d, DT IRQ=%d, SW IRQ=%d\n",
            clk_irq, dt_irq, sw_irq);

    return 0;

err_class:
    class_destroy(rotary_class);

err_chrdev:
    unregister_chrdev(rotary_major, DEVICE_NAME);

err_irq_sw:
    free_irq(sw_irq, &sw_irq_cookie);

err_irq_dt:
    free_irq(dt_irq, &dt_irq_cookie);

err_irq_clk:
    free_irq(clk_irq, &clk_irq_cookie);

err_gpio_sw:
    gpio_free(GPIO_SW);

err_gpio_dt:
    gpio_free(GPIO_DT);

err_gpio_clk:
    gpio_free(GPIO_CLK);

    pr_err("rotary: initialization failed: %d\n", ret);

    return ret;
}

static void __exit rotary_exit(void)
{
    /* GPIO별 IRQ 해제 */
    free_irq(sw_irq, &sw_irq_cookie);
    free_irq(dt_irq, &dt_irq_cookie);
    free_irq(clk_irq, &clk_irq_cookie);

    /* 문자 장치 해제 */
    device_destroy(rotary_class, MKDEV(rotary_major, 0));
    class_destroy(rotary_class);
    unregister_chrdev(rotary_major, DEVICE_NAME);

    /* GPIO 자원 해제 */
    gpio_free(GPIO_SW);
    gpio_free(GPIO_DT);
    gpio_free(GPIO_CLK);

    pr_info("rotary: /dev/%s removed\n", DEVICE_NAME);
}

module_init(rotary_init);
module_exit(rotary_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Rotary encoder input driver");
