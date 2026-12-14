
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/uaccess.h>
#include <linux/interrupt.h>
#include <linux/semaphore.h>
#include <linux/jiffies.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>

#define DEVICE_NAME "button"

#define GPIO_BASE 512
#define BUTTON_GPIO (GPIO_BASE + 19)
#define BUTTON_DEBOUNCE_MS 20

static int major;
static struct device *dev;
static struct class *cls;

static struct gpio_desc *button_desc;
static int gpio_virq = -1;
static int button_irq_cookie;

static unsigned long last_button_event;
static struct semaphore my_semaphore;

static int button_open(struct inode *inode, struct file *file)
{
    pr_info("Device driver %s is opened.\n", DEVICE_NAME);
    return 0;
}

static int button_release(struct inode *inode, struct file *file)
{
    pr_info("Device driver %s is closed.\n", DEVICE_NAME);
    return 0;
}

static ssize_t button_read(struct file *filp,
                           char __user *buff,
                           size_t len, loff_t *off)
{
    char button_value = '1';

    if (len == 0)
        return 0;

    /* 비차단 및 차단 읽기 처리 */
    if (filp->f_flags & O_NONBLOCK) {
        if (down_trylock(&my_semaphore))
            return -EAGAIN;
    } else {
        if (down_interruptible(&my_semaphore))
            return -ERESTARTSYS;
    }

    /* 버튼 이벤트를 사용자 공간으로 전달 */
    if (copy_to_user(buff, &button_value, 1)) {
        up(&my_semaphore);
        return -EFAULT;
    }

    return 1;
}

static const struct file_operations button_fops = {
    .owner = THIS_MODULE,
    .read = button_read,
    .open = button_open,
    .release = button_release,
};

static irqreturn_t button_irq_handler(int irq, void *dev_id)
{
    /* 버튼 디바운싱 */
    if (time_before(jiffies, last_button_event +
                    msecs_to_jiffies(BUTTON_DEBOUNCE_MS))) {
        return IRQ_HANDLED;
    }

    last_button_event = jiffies;

    pr_info("button press detected\n");

    /* 버튼 입력 이벤트 저장 */
    up(&my_semaphore);

    return IRQ_HANDLED;
}

static int __init button_init(void)
{
    int ret;

    sema_init(&my_semaphore, 0);

    last_button_event =
        jiffies - msecs_to_jiffies(BUTTON_DEBOUNCE_MS);

    /* GPIO 19 확보 */
    ret = gpio_request(BUTTON_GPIO, DEVICE_NAME);
    if (ret) {
        pr_err("button: GPIO request failed: %d\n", ret);
        return ret;
    }

    /* GPIO descriptor 획득 */
    button_desc = gpio_to_desc(BUTTON_GPIO);
    if (!button_desc) {
        ret = -ENODEV;
        goto err_gpio;
    }

    /* GPIO 입력 모드 설정 */
    ret = gpiod_direction_input(button_desc);
    if (ret)
        goto err_gpio;

    /* GPIO 19의 개별 IRQ 번호 획득 */
    gpio_virq = gpiod_to_irq(button_desc);
    if (gpio_virq < 0) {
        ret = gpio_virq;
        goto err_gpio;
    }

    /* 하강 에지 인터럽트 등록 */
    ret = request_irq(gpio_virq,
                      button_irq_handler,
                      IRQF_TRIGGER_FALLING,
                      "button_irq",
                      &button_irq_cookie);

    if (ret) {
        pr_err("button: IRQ request failed: %d\n", ret);
        goto err_gpio;
    }

    /* 문자 장치 등록 */
    major = register_chrdev(0, DEVICE_NAME, &button_fops);
    if (major < 0) {
        ret = major;
        goto err_irq;
    }

    /* 장치 클래스 생성 */
    cls = class_create(DEVICE_NAME);
    if (IS_ERR(cls)) {
        ret = PTR_ERR(cls);
        goto err_chrdev;
    }

    /* 장치 파일 생성 */
    dev = device_create(cls, NULL, MKDEV(major, 0),
                        NULL, DEVICE_NAME);

    if (IS_ERR(dev)) {
        ret = PTR_ERR(dev);
        goto err_class;
    }

    pr_info("button: registered (/dev/%s), GPIO=%d, IRQ=%d\n",
            DEVICE_NAME, BUTTON_GPIO, gpio_virq);

    return 0;

err_class:
    class_destroy(cls);

err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);

err_irq:
    free_irq(gpio_virq, &button_irq_cookie);

err_gpio:
    gpio_free(BUTTON_GPIO);

    return ret;
}

static void __exit button_exit(void)
{
    free_irq(gpio_virq, &button_irq_cookie);

    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    gpio_free(BUTTON_GPIO);

    pr_info("button: removed\n");
}

module_init(button_init);
module_exit(button_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Reset button input driver");
