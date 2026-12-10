#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/fs.h>
#include <linux/device.h>
#include <linux/uaccess.h>
#include <linux/io.h>
#include <linux/delay.h>
#include <linux/string.h>

#define DEVICE_NAME     "lcd1602"
#define GPIO_BASE_ADDR  0xFE200000UL /* RPi 4B */

#define LCD_RS          27
#define LCD_E           22
#define LCD_D4          25
#define LCD_D5          24
#define LCD_D6          23
#define LCD_D7          18

#define LCD_MAGIC       0xBD
#define LCD_CLEAR       _IO(LCD_MAGIC, 0)

static int major;
static struct class *cls;
static volatile uint32_t *gpfsel1;
static volatile uint32_t *gpfsel2;
static volatile uint32_t *gpset0;
static volatile uint32_t *gpclr0;

static inline void write_1bit(uint8_t val, int pin)
{
    if (val & 0x1)
        *gpset0 = (1U << pin);
    else
        *gpclr0 = (1U << pin);
}

static void write_low_4bits(uint8_t d)
{
    write_1bit(1, LCD_E);
    udelay(1);

    d &= 0x0F;
    write_1bit(d >> 0, LCD_D4);
    write_1bit(d >> 1, LCD_D5);
    write_1bit(d >> 2, LCD_D6);
    write_1bit(d >> 3, LCD_D7);
    udelay(1);

    write_1bit(0, LCD_E);
    udelay(100);
}

static void send_cmd(uint8_t cmd)
{
    write_1bit(0, LCD_RS);
    write_low_4bits(cmd >> 4);
    write_low_4bits(cmd);
}

static void send_data(uint8_t data)
{
    write_1bit(1, LCD_RS);
    write_low_4bits(data >> 4);
    write_low_4bits(data);
}

static void lcd_hw_init(void)
{
    msleep(20);
    write_low_4bits(0x03);
    msleep(5);
    write_low_4bits(0x03);
    udelay(150);
    write_low_4bits(0x03);
    udelay(150);
    write_low_4bits(0x02);
    udelay(150);

    send_cmd(0x28); /* 4-bit, 2 lines, 5x8 dots */
    send_cmd(0x0C); /* Display ON, Cursor OFF */
    send_cmd(0x06); /* Entry mode: increment */
    send_cmd(0x01); /* Clear display */
    msleep(2);
}

static int lcd_open(struct inode *inode, struct file *file)
{
    return 0;
}

static int lcd_release(struct inode *inode, struct file *file)
{
    return 0;
}

static ssize_t lcd_write(struct file *filp, const char __user *buff,
                         size_t len, loff_t *off)
{
    char kbuf[36] = {0};
    char line1[17];
    char line2[17];
    const char *nl;
    size_t copy_len;
    int i;

    if (len == 0)
        return 0;

    copy_len = min(len, sizeof(kbuf) - 1);
    if (copy_from_user(kbuf, buff, copy_len) != 0)
        return -EFAULT;
    kbuf[copy_len] = '\0';

    memset(line1, ' ', 16);
    line1[16] = '\0';
    memset(line2, ' ', 16);
    line2[16] = '\0';

    nl = strchr(kbuf, '\n');
    if (nl) {
        int l1_len = min_t(int, (int)(nl - kbuf), 16);
        for (i = 0; i < l1_len; i++) {
            if (kbuf[i] != '\r')
                line1[i] = kbuf[i];
        }
        for (i = 0; i < 16 && nl[1 + i] != '\0'; i++) {
            if (nl[1 + i] == '\n' || nl[1 + i] == '\r')
                break;
            line2[i] = nl[1 + i];
        }
    } else {
        for (i = 0; i < 16 && kbuf[i] != '\0'; i++) {
            if (kbuf[i] != '\r')
                line1[i] = kbuf[i];
        }
        for (i = 0; i < 16 && kbuf[16 + i] != '\0'; i++) {
            if (kbuf[16 + i] != '\r')
                line2[i] = kbuf[16 + i];
        }
    }

    send_cmd(0x80); /* Line 1 start */
    udelay(50);
    for (i = 0; i < 16; i++)
        send_data((uint8_t)line1[i]);

    send_cmd(0xC0); /* Line 2 start */
    udelay(50);
    for (i = 0; i < 16; i++)
        send_data((uint8_t)line2[i]);

    return len;
}

static long lcd_ioctl(struct file *filep, unsigned int cmd, unsigned long arg)
{
    switch (cmd) {
    case LCD_CLEAR:
        send_cmd(0x01);
        msleep(2);
        break;
    default:
        return -ENOTTY;
    }
    return 0;
}

static const struct file_operations lcd_fops = {
    .owner          = THIS_MODULE,
    .open           = lcd_open,
    .release        = lcd_release,
    .write          = lcd_write,
    .unlocked_ioctl = lcd_ioctl,
};

static int __init lcd_init(void)
{
    int ret;
    struct device *dev;

    /* GPIO 메모리 매핑 */
    gpfsel1 = ioremap(GPIO_BASE_ADDR | 0x04, 4);
    gpfsel2 = ioremap(GPIO_BASE_ADDR | 0x08, 4);
    gpset0  = ioremap(GPIO_BASE_ADDR | 0x1C, 4);
    gpclr0  = ioremap(GPIO_BASE_ADDR | 0x28, 4);

    /* GPIO 메모리 매핑 실패 확인 */
    if (!gpfsel1 || !gpfsel2 || !gpset0 || !gpclr0) {
        pr_err("lcd1602: GPIO mapping failed\n");
        ret = -ENOMEM;
        goto err_unmap;
    }

    /* Pin 18 -> FSEL18 (GPFSEL1 bits 26-24) */
    *gpfsel1 = (*gpfsel1 & ~(7U << 24)) | (1U << 24);

    /* Pins 22, 23, 24, 25, 27 */
    *gpfsel2 = (*gpfsel2 & ~(7U << 12)) | (1U << 12);
    *gpfsel2 = (*gpfsel2 & ~(7U << 15)) | (1U << 15);
    *gpfsel2 = (*gpfsel2 & ~(7U << 18)) | (1U << 18);
    *gpfsel2 = (*gpfsel2 & ~(7U << 21)) | (1U << 21);
    *gpfsel2 = (*gpfsel2 & ~(7U << 27)) | (1U << 27);

    *gpclr0 = (1U << LCD_RS) | (1U << LCD_E) |
              (1U << LCD_D4) | (1U << LCD_D5) |
              (1U << LCD_D6) | (1U << LCD_D7);

    /* LCD 하드웨어 초기화 */
    lcd_hw_init();

    /* 문자 장치 등록 */
    major = register_chrdev(0, DEVICE_NAME, &lcd_fops);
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

    pr_info("lcd1602: registered (/dev/%s)\n", DEVICE_NAME);
    return 0;

err_class:
    class_destroy(cls);

err_chrdev:
    unregister_chrdev(major, DEVICE_NAME);

err_hw:
    /* LCD 초기화 이후 오류 발생 시 화면 초기화 */
    send_cmd(0x01);
    msleep(2);

err_unmap:
    /* 정상적으로 매핑된 자원만 해제 */
    if (gpclr0)
        iounmap(gpclr0);

    if (gpset0)
        iounmap(gpset0);

    if (gpfsel2)
        iounmap(gpfsel2);

    if (gpfsel1)
        iounmap(gpfsel1);

    return ret;
}

static void __exit lcd_exit(void)
{
    /* 장치 파일 및 문자 장치 등록 해제 */
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    /* LCD 화면 초기화 */
    send_cmd(0x01);
    msleep(2);

    /* GPIO 메모리 매핑 해제 */
    iounmap(gpclr0);
    iounmap(gpset0);
    iounmap(gpfsel2);
    iounmap(gpfsel1);
}

module_init(lcd_init);
module_exit(lcd_exit);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("LCD1602 output driver");
