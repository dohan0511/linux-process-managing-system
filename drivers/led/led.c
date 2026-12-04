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
    major = register_chrdev(0, DEVICE_NAME, &led_fops);
    if (major < 0)
        return major;

    cls = class_create(DEVICE_NAME);
    if (IS_ERR(cls)) {
        unregister_chrdev(major, DEVICE_NAME);
        return PTR_ERR(cls);
    }

    device_create(cls, NULL, MKDEV(major, 0), NULL, DEVICE_NAME);

    gpfsel2 = ioremap(GPIO_BASE_ADDR | 0x08, 4);
    gpset0  = ioremap(GPIO_BASE_ADDR | 0x1C, 4);
    gpclr0  = ioremap(GPIO_BASE_ADDR | 0x28, 4);

    /* Pin 20 -> FSEL20 (bits 2-0), Pin 21 -> FSEL21 (bits 5-3) */
    *gpfsel2 = (*gpfsel2 & ~(7U << 0)) | (1U << 0);
    *gpfsel2 = (*gpfsel2 & ~(7U << 3)) | (1U << 3);
    *gpclr0  = (1U << LED_RED_PIN) | (1U << LED_GREEN_PIN);

    pr_info("led: registered (/dev/%s)\n", DEVICE_NAME);
    return 0;
}

static void __exit led_exit(void)
{
    *gpclr0 = (1U << LED_RED_PIN) | (1U << LED_GREEN_PIN);
    iounmap(gpfsel2);
    iounmap(gpset0);
    iounmap(gpclr0);
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);
}

module_init(led_init);
module_exit(led_exit);
MODULE_LICENSE("GPL");