#include <linux/atomic.h>
#include <linux/cdev.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/printk.h>
#include <linux/types.h>
#include <linux/uaccess.h>
#include <linux/version.h>

#include <linux/interrupt.h>
#include <linux/semaphore.h>

#include <linux/of.h>
#include <linux/of_address.h>
#include <linux/of_irq.h>

#include <asm/io.h>
#include <asm/uaccess.h>

// Prototypes
static int button_open(struct inode *, struct file *);
static int button_release(struct inode *, struct file *);
static ssize_t button_read(struct file *, char __user *, size_t, loff_t *);

#define DEVICE_NAME "button"

static int major;
static struct device *dev;
static struct class *cls;

#define GPIO_BASE_ADDR 0xFE200000 // RPI4B
#define GPIO_INTC_NAME "brcm,bcm2711-gpio" // RPI4B
#define BUTTON_DEBOUNCE_MS 20

static int gpio_virq = -1;
static int button_irq_cookie;
static unsigned long last_button_event; // Timestamp of the last button event

// GPIO 19
static volatile uint32_t *gpsel1;
static volatile uint32_t *gpfen0;
static volatile uint32_t *gpeds0;

static struct semaphore my_semaphore;

static struct file_operations button_fops = {
    .owner = THIS_MODULE,
    .read = button_read,
    .open = button_open,
    .release = button_release,
};

static ssize_t button_read(struct file *filp, char __user *buff, size_t len, loff_t *off)
{
    char button_value = '1';

    if (len == 0)
        return 0;

    // 비차단 모드에서는 버튼 입력이 없으면 즉시 반환
    if (filp->f_flags & O_NONBLOCK) {
        if (down_trylock(&my_semaphore))
            return -EAGAIN;
    } else {
        // 차단 모드에서는 버튼 입력이 발생할 때까지 대기
        if (down_interruptible(&my_semaphore))
            return -ERESTARTSYS;
    }

    // 버튼 입력 데이터를 사용자 공간으로 전달
    if (copy_to_user(buff, &button_value, 1)) {
        up(&my_semaphore);
        return -EFAULT;
    }

    return 1;
}

static irqreturn_t button_irq_handler(int irq, void *dev)
{
    if ((*gpeds0 >> 19) & 0x1) {
        *gpeds0 = (0x1 << 19); // Clear the event detect status for GPIO 19

        // Debounce the button press
        if (time_before(jiffies, last_button_event +
                        msecs_to_jiffies(BUTTON_DEBOUNCE_MS))) {
            return IRQ_HANDLED;
        }

        last_button_event = jiffies;
        pr_info("button press detected\n");

        // 버튼 입력 이벤트 저장
        up(&my_semaphore);

        return IRQ_HANDLED;
    }

    return IRQ_NONE;
}

static int register_handler_gpio(irqreturn_t (*handler)(int, void *), char* handler_name)
{
    struct device_node* gpio_node;
    int ret, virq;

    gpio_node = of_find_compatible_node(NULL, NULL, GPIO_INTC_NAME);
    if (!gpio_node) {
        pr_err("Failed to find %s node\n", GPIO_INTC_NAME);
        return -ENODEV;
    }

    virq = of_irq_get(gpio_node, 0);
    of_node_put(gpio_node);
    if (virq <= 0) {
        pr_err("Failed to map GPIO Bank 0 irq\n");
        return virq ? virq : -EINVAL;
    } else {
        pr_info("Mapped GPIO Bank 0 irq %d\n", virq);
    }

    ret = request_irq(virq, handler, IRQF_SHARED,
                  handler_name, &button_irq_cookie);
    if (ret) {
        pr_err("Error %d register IRQ %d\n", ret, virq);
        return ret;
    }

    return virq;
}

static int __init button_init(void)
{
    int ret;

    /* 버튼 이벤트 및 디바운싱 초기화 */
    sema_init(&my_semaphore, 0);

    last_button_event =
        jiffies - msecs_to_jiffies(BUTTON_DEBOUNCE_MS);

    /* GPIO 메모리 매핑 */
    gpsel1 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x04, 4);
    gpfen0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x58, 4);
    gpeds0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x40, 4);

    /* GPIO 메모리 매핑 실패 확인 */
    if (!gpsel1 || !gpfen0 || !gpeds0) {
        pr_err("Failed to map GPIO registers\n");
        ret = -ENOMEM;
        goto err_unmap;
    }

    /* GPIO 19 입력 모드 설정 */
    *gpsel1 &= ~(7U << 27);

    /* 기존 하강 에지 감지 중지 및 이벤트 초기화 */
    *gpfen0 &= ~(1U << 19);
    *gpeds0 = (1U << 19);

    /* 공유 IRQ 등록 */
    gpio_virq = register_handler_gpio(button_irq_handler,
                                     "button_irq");

    if (gpio_virq < 0) {
        pr_err("Module cannot be initialized\n");
        ret = gpio_virq;
        goto err_unmap;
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

    /* 하강 에지 감지 활성화 */
    *gpeds0 = (1U << 19);
    *gpfen0 |= (1U << 19);

    pr_info("button: registered (/dev/%s)\n", DEVICE_NAME);

    return 0;

err_class:
    class_destroy(cls);

err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);

err_irq:
    *gpfen0 &= ~(1U << 19);
    *gpeds0 = (1U << 19);
    free_irq(gpio_virq, &button_irq_cookie);

err_unmap:
    if (gpeds0)
        iounmap(gpeds0);

    if (gpfen0)
        iounmap(gpfen0);

    if (gpsel1)
        iounmap(gpsel1);

    return ret;
}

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

static void unregister_handler_gpio(int virq)
{
    free_irq(virq, &button_irq_cookie);
}

static void __exit button_exit(void)
{
    /* GPIO 인터럽트 발생 중지 */
    *gpfen0 &= ~(1U << 19);
    *gpeds0 = (1U << 19);

    /* 공유 IRQ 해제 */
    unregister_handler_gpio(gpio_virq);

    /* 장치 파일 및 문자 장치 등록 해제 */
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    /* GPIO 메모리 매핑 해제 */
    iounmap(gpeds0);
    iounmap(gpfen0);
    iounmap(gpsel1);
}

module_init(button_init);
module_exit(button_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Reset button input driver");
