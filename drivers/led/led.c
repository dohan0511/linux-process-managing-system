#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/io.h>

#define DEVICE_NAME     "led"
#define GPIO_BASE_ADDR  0xFE200000UL /* RPi 4B */
#define LED_RED_PIN     20
#define LED_GREEN_PIN   21

static int major;
static struct class *cls;
static volatile uint32_t *gpfsel2;
static volatile uint32_t *gpset0;
static volatile uint32_t *gpclr0;

static int led_open(struct inode *inode, struct file *file)
{
    return 0;
}

static int led_release(struct inode *inode, struct file *file)
{
    return 0;
}

static ssize_t led_write(struct file *filp, const char __user *buff,
                         size_t len, loff_t *off)
{
    char cmd;

    if (len == 0)
        return 0;
    if (get_user(cmd, buff) != 0)
        return -EFAULT;

    if (cmd == '1') {
        *gpset0 = (1U << LED_GREEN_PIN);
        *gpclr0 = (1U << LED_RED_PIN);
    } else if (cmd == '2') {
        *gpset0 = (1U << LED_RED_PIN);
        *gpclr0 = (1U << LED_GREEN_PIN);
    } else {
        *gpclr0 = (1U << LED_RED_PIN) | (1U << LED_GREEN_PIN);
    }

    return len;
}

static const struct file_operations led_fops = {
    .owner   = THIS_MODULE,
    .open    = led_open,
    .release = led_release,
    .write   = led_write,
};

static int __init led_init(void)
{
    int ret;
    struct device *dev;

    /* GPIO 메모리 매핑 */
    gpfsel2 = ioremap(GPIO_BASE_ADDR | 0x08, 4);
    gpset0  = ioremap(GPIO_BASE_ADDR | 0x1C, 4);
    gpclr0  = ioremap(GPIO_BASE_ADDR | 0x28, 4);

    /* GPIO 메모리 매핑 실패 확인 */
    if (!gpfsel2 || !gpset0 || !gpclr0) {
        pr_err("led: GPIO mapping failed\n");
        ret = -ENOMEM;
        goto err_unmap;
    }

    /* Pin 20 -> FSEL20 (bits 2-0) */
    /* Pin 21 -> FSEL21 (bits 5-3) */
    *gpfsel2 = (*gpfsel2 & ~(7U << 0)) | (1U << 0);
    *gpfsel2 = (*gpfsel2 & ~(7U << 3)) | (1U << 3);

    /* LED 초기 상태: 전체 소등 */
    *gpclr0 = (1U << LED_RED_PIN) | (1U << LED_GREEN_PIN);

    /* 문자 장치 등록 */
    major = register_chrdev(0, DEVICE_NAME, &led_fops);
    if (major < 0) {
        ret = major;
        goto err_hw;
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

    pr_info("led: registered (/dev/%s)\n", DEVICE_NAME);
    return 0;

err_class:
    class_destroy(cls);

err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);

err_hw:
    /* 하드웨어 초기화 이후 오류 발생 시 전체 소등 */
    *gpclr0 = (1U << LED_RED_PIN) | (1U << LED_GREEN_PIN);

err_unmap:
    /* 정상적으로 매핑된 자원만 해제 */
    if (gpclr0)
        iounmap(gpclr0);

    if (gpset0)
        iounmap(gpset0);

    if (gpfsel2)
        iounmap(gpfsel2);

    return ret;
}

static void __exit led_exit(void)
{
    /* 장치 파일 및 문자 장치 등록 해제 */
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    /* LED 전체 소등 */
    *gpclr0 = (1U << LED_RED_PIN) | (1U << LED_GREEN_PIN);

    /* GPIO 메모리 매핑 해제 */
    iounmap(gpclr0);
    iounmap(gpset0);
    iounmap(gpfsel2);
}

module_init(led_init);
module_exit(led_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("LED status output driver");
