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
    if (!virq) {
        pr_err("Failed to map GPIO Bank 0 irq\n");
        return -EINVAL;
    } else {
        pr_info("Mapped GPIO Bank 0 irq %d\n", virq);
    }

    ret = request_irq(virq, handler, 0, handler_name, dev);
    if (ret) {
        pr_err("Error %d register IRQ %d\n", ret, virq);
        irq_dispose_mapping(virq);
        return -EINVAL;
    }

    return virq;
}

static int __init button_init(void)
{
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

    gpio_virq = register_handler_gpio(button_irq_handler, "button_irq");
    if (gpio_virq < 0) {
        pr_err("Module cannot be initialized\n");
        device_destroy(cls, MKDEV(major, 0));
        class_destroy(cls);
        unregister_chrdev(major, DEVICE_NAME);
        return -EINVAL;
    }

    gpsel1 = (uint32_t*) ioremap(GPIO_BASE_ADDR + 0x04, 4);
    gpfen0 = (uint32_t*) ioremap(GPIO_BASE_ADDR + 0x58, 4);
    gpeds0 = (uint32_t*) ioremap(GPIO_BASE_ADDR + 0x40, 4);

    *gpsel1 = (*gpsel1) & ~(0x7 << 27);
    *gpfen0 |= (0x1 << 19);
    *gpeds0 = 0x1 << 19;

    sema_init(&my_semaphore, 0);

    return 0;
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
    irq_dispose_mapping(virq);
}

static void __exit button_exit(void)
{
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
