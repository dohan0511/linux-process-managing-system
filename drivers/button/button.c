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
static unsigned long last_button_event; // Timestamp of the last button event

// GPIO 19
static volatile uint32_t *gpsel1;
static volatile uint32_t *gpfen0;
static volatile uint32_t *gpeds0;

static struct semaphore my_semaphore;

static struct file_operations button_fops = {
    .read = button_read,
    .open = button_open,
    .release = button_release,
};

static ssize_t button_read(struct file *filp, char __user *buff, size_t len, loff_t *off)
{
    down_interruptible(&my_semaphore);

    return 0;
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

        if (!list_empty(&my_semaphore.wait_list)) {
            up(&my_semaphore);
        }

        return IRQ_HANDLED;
    }

    return 0;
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

    ret = request_irq(virq, handler, IRQF_SHARED, handler_name, dev);
    if (ret) {
        pr_err("Error %d register IRQ %d\n", ret, virq);
        return ret;
    }

    return virq;
}

static int __init button_init(void)
{
    int ret;

    // Initialize the last_button_event to ensure the first button press is registered
    last_button_event = jiffies - msecs_to_jiffies(BUTTON_DEBOUNCE_MS);

    major = register_chrdev(0, DEVICE_NAME, &button_fops);
    if (major < 0) {
        pr_info("Registering button device failed with %d\n", major);
        return major;
    }

    pr_info("This device was assigned major number %d\n", major);

    cls = class_create(DEVICE_NAME);
    dev = device_create(cls, NULL, MKDEV(major, 0), NULL, DEVICE_NAME);
    pr_info("Device created on /dev/%s\n", DEVICE_NAME);

    gpsel1 = (uint32_t*) ioremap(GPIO_BASE_ADDR + 0x04, 4);
    gpfen0 = (uint32_t*) ioremap(GPIO_BASE_ADDR + 0x58, 4);
    gpeds0 = (uint32_t*) ioremap(GPIO_BASE_ADDR + 0x40, 4);
    if (!gpsel1 || !gpfen0 || !gpeds0) {
        pr_err("Failed to map GPIO registers\n");
        ret = -ENOMEM;
        goto err_gpio;
    }

    *gpsel1 = (*gpsel1) & ~(0x7 << 27);
    *gpeds0 = 0x1 << 19;

    sema_init(&my_semaphore, 0);

    gpio_virq = register_handler_gpio(button_irq_handler, "button_irq");
    if (gpio_virq < 0) {
        pr_err("Module cannot be initialized\n");
        ret = gpio_virq;
        goto err_gpio;
    }

    *gpfen0 |= (0x1 << 19);

    return 0;

err_gpio:
    if (gpfen0)
        *gpfen0 &= ~(0x1 << 19);
    if (gpeds0) {
        *gpeds0 = 0x1 << 19;
        iounmap(gpeds0);
    }
    if (gpfen0)
        iounmap(gpfen0);
    if (gpsel1)
        iounmap(gpsel1);
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);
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
    free_irq(virq, dev);
}

static void __exit button_exit(void)
{
    *gpfen0 &= ~(0x1 << 19);
    *gpeds0 = 0x1 << 19;
    unregister_handler_gpio(gpio_virq);
    device_destroy(cls, MKDEV(major, 0));
    class_destroy(cls);
    unregister_chrdev(major, DEVICE_NAME);

    iounmap(gpsel1);
    iounmap(gpfen0);
    iounmap(gpeds0);
}

module_init(button_init);
module_exit(button_exit);

MODULE_LICENSE("GPL");
