#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/io.h>
#include <linux/delay.h>

#define DEVICE_NAME     "buzzer"
#define GPIO_BASE_ADDR  0xFE200000UL /* RPi 4B */
#define BUZZER_PIN      26

static int major;
static struct class *cls;
static volatile uint32_t *gpfsel2;
static volatile uint32_t *gpset0;
static volatile uint32_t *gpclr0;

static int buzzer_open(struct inode *inode, struct file *file)
{
    return 0;
}

static int buzzer_release(struct inode *inode, struct file *file)
{
    return 0;
}

static ssize_t buzzer_write(struct file *filp, const char __user *buff,
                            size_t len, loff_t *off)
{
    char cmd;

    if (len == 0)
        return 0;
    if (get_user(cmd, buff) != 0)
        return -EFAULT;

    if (cmd == '1') {
        *gpset0 = (1U << BUZZER_PIN);
        msleep(300);
        *gpclr0 = (1U << BUZZER_PIN);
    } else {
        *gpclr0 = (1U << BUZZER_PIN);
    }

    return len;
}

static const struct file_operations buzzer_fops = {
    .owner   = THIS_MODULE,
    .open    = buzzer_open,
    .release = buzzer_release,
    .write   = buzzer_write,
};

static int __init buzzer_init(void)
{
    int ret;
    struct device *dev;

    /* GPIO 메모리 매핑 */
    gpfsel2 = ioremap(GPIO_BASE_ADDR | 0x08, 4);
    gpset0  = ioremap(GPIO_BASE_ADDR | 0x1C, 4);
    gpclr0  = ioremap(GPIO_BASE_ADDR | 0x28, 4);

    /* GPIO 메모리 매핑 실패 확인 */
    if (!gpfsel2 || !gpset0 || !gpclr0) {
        pr_err("buzzer: GPIO mapping failed\n");
        ret = -ENOMEM;
        goto err_unmap;
    }

    /* Pin 26 -> FSEL26 (bits 20-18) */
    *gpfsel2 = (*gpfsel2 & ~(7U << 18)) | (1U << 18);

    /* Buzzer 초기 상태: OFF */
    *gpclr0 = (1U << BUZZER_PIN);

    /* 문자 장치 등록 */
    major = register_chrdev(0, DEVICE_NAME, &buzzer_fops);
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

    pr_info("buzzer: registered (/dev/%s)\n", DEVICE_NAME);
    return 0;

err_class:
    class_destroy(cls);

err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);

err_hw:
    /* 하드웨어 초기화 이후 오류 발생 시 Buzzer 정지 */
    *gpclr0 = (1U << BUZZER_PIN);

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

static void __exit buzzer_exit(void)
{
    /* 장치 파일 및 문자 장치 등록 해제 */
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    /* Buzzer 정지 */
    *gpclr0 = (1U << BUZZER_PIN);

    /* GPIO 메모리 매핑 해제 */
    iounmap(gpclr0);
    iounmap(gpset0);
    iounmap(gpfsel2);
}

module_init(buzzer_init);
module_exit(buzzer_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Buzzer alert output driver");
