#include <linux/device.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/interrupt.h>
#include <linux/jiffies.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_irq.h>
#include <linux/semaphore.h>
#include <linux/spinlock.h>
#include <linux/string.h>
#include <linux/types.h>
#include <linux/uaccess.h>

#include <asm/io.h>

/* 라즈베리 파이 4의 BCM2711 GPIO 레지스터 주소 */
#define DEVICE_NAME "rotary"
#define GPIO_BASE_ADDR 0xFE200000
#define GPIO_INTC_NAME "brcm,bcm2711-gpio"

/* CLK/DT는 인코더의 두 채널, SW는 푸시 스위치. */
#define GPIO_CLK 5
#define GPIO_DT 6
#define GPIO_SW 13

#define GPIO_CLK_MASK (1U << GPIO_CLK)
#define GPIO_DT_MASK (1U << GPIO_DT)
#define GPIO_SW_MASK (1U << GPIO_SW)
#define ROTARY_GPIO_MASK (GPIO_CLK_MASK | GPIO_DT_MASK | GPIO_SW_MASK)

/* SW는 active-low 입력으로 소프트웨어 디바운싱을 적용하고, CLK/DT는 쿼드러처 방식으로 디코딩. */
#define SW_DEBOUNCE_MS 20
/* CLK/DT의 유효한 상태 전이 4회를 인코더 한 칸(detent)으로 처리. */
#define ROTARY_STEPS_PER_DETENT 4
#define EVENT_QUEUE_SIZE 32

/* 이벤트 값은 rotary_read()에서 사용자 공간에 전달할 문자열로 변환. */
#define ROTARY_EVENT_CW 1
#define ROTARY_EVENT_CCW 2
#define ROTARY_EVENT_SW 3

static int rotary_major;
static struct device *rotary_device;
static struct class *rotary_class;
static int rotary_irq = -1;
static int rotary_irq_cookie;

static volatile uint32_t *gpfsel0;
static volatile uint32_t *gpfsel1;
static volatile uint32_t *gpren0;
static volatile uint32_t *gpfen0;
static volatile uint32_t *gplev0;
static volatile uint32_t *gpeds0;

static DEFINE_SPINLOCK(event_lock);
static struct semaphore event_semaphore;
static unsigned char event_queue[EVENT_QUEUE_SIZE];
static unsigned int event_head;
static unsigned int event_tail;
static unsigned int event_count;

static unsigned int previous_state;
static int rotary_position;
static unsigned long last_switch_event;

/*
 * 인덱스 = (이전 CLK/DT 상태 << 2) | 현재 CLK/DT 상태.
 * 서로 인접한 그레이 코드 전이는 +1 또는 -1로 누적하고,
 * 유효하지 않은 전이는 0으로 처리. 누적값의 부호가 회전 방향을 결정.
 */
static const signed char transition_table[16] = {
	0, -1, 1, 0,
	1, 0, 0, -1,
	-1, 0, 0, 1,
	0, 1, -1, 0,
};

static void queue_event(unsigned char event)
{
	unsigned long flags;
	bool queued = false;

	/* IRQ 핸들러는 이벤트를 넣고 read()는 이벤트를 꺼내므로 스핀락으로 보호. */
	spin_lock_irqsave(&event_lock, flags);
	if (event_count < EVENT_QUEUE_SIZE) {
		event_queue[event_tail] = event;
		event_tail = (event_tail + 1) % EVENT_QUEUE_SIZE;
		event_count++;
		queued = true;
	}
	spin_unlock_irqrestore(&event_lock, flags);

	/* 큐에 이벤트를 기록한 뒤 대기 중인 reader 하나를 깨움. */
	if (queued)
		up(&event_semaphore);
	else
		pr_warn_ratelimited("rotary: event queue full; dropping event\n");
}

static ssize_t rotary_read(struct file *file, char __user *buffer,
			  size_t length, loff_t *offset)
{
	unsigned char event;
	const char *message;
	size_t message_length;
	unsigned long flags;

	/* 반환 레코드 중 "CCW\n"가 가장 긴 레코드. 따라서 버퍼가 4바이트보다 작으면 거부. */
	if (length < 4)
		return -EINVAL;

	/* 비차단 모드에서는 이벤트가 없으면 즉시 반환. */
	if (file->f_flags & O_NONBLOCK) {
		if (down_trylock(&event_semaphore))
			return -EAGAIN;
	} else {
		/* 차단 모드에서는 이벤트가 발생할 때까지 대기. */
		if (down_interruptible(&event_semaphore))
			return -ERESTARTSYS;
	}

	/* 공유 큐에서 이벤트 레코드 하나를 꺼냄. */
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

static irqreturn_t rotary_irq_handler(int irq, void *dev_id)
{
	unsigned int pending;

	/* GPIO 뱅크 IRQ를 공유하므로 이 드라이버가 담당하는 GPIO 이벤트만 처리. */
	pending = *gpeds0 & ROTARY_GPIO_MASK;
	if (!pending)
		return IRQ_NONE;

	/* GPEDS는 해당 비트에 1을 써서 지우는 레지스터이므로, 이 드라이버의 pending 비트만 사용. */
	*gpeds0 = pending;

	if (pending & (GPIO_CLK_MASK | GPIO_DT_MASK)) {
		unsigned int levels = *gplev0;
		/* 상태값에서 CLK를 상위 비트, DT를 하위 비트로 표현. */
		unsigned int current_state =
			(((levels & GPIO_CLK_MASK) != 0) << 1) |
			((levels & GPIO_DT_MASK) != 0);
		unsigned int transition =
			(previous_state << 2) | current_state;

		rotary_position += transition_table[transition];
		previous_state = current_state;

		/* 한 칸 회전이 완료되면 이벤트를 하나 발생시키고 누적 전이를 초기화. */
		if (rotary_position >= ROTARY_STEPS_PER_DETENT) {
			rotary_position = 0;
			queue_event(ROTARY_EVENT_CW);
		} else if (rotary_position <= -ROTARY_STEPS_PER_DETENT) {
			rotary_position = 0;
			queue_event(ROTARY_EVENT_CCW);
		}
	}

	/* SW는 falling edge만 감지하며, active-low 버튼의 눌림을 의미. */
	if ((pending & GPIO_SW_MASK) &&
	    time_after_eq(jiffies, last_switch_event +
			  msecs_to_jiffies(SW_DEBOUNCE_MS))) {
		last_switch_event = jiffies;
		queue_event(ROTARY_EVENT_SW);
	}

	return IRQ_HANDLED;
}

static int register_handler_gpio(void)
{
	struct device_node *gpio_node;
	int irq;
	int ret;

	gpio_node = of_find_compatible_node(NULL, NULL, GPIO_INTC_NAME);
	if (!gpio_node) {
		pr_err("rotary: failed to find %s node\n", GPIO_INTC_NAME);
		return -ENODEV;
	}

	irq = of_irq_get(gpio_node, 0);
	of_node_put(gpio_node);
	if (irq <= 0) {
		pr_err("rotary: failed to map GPIO bank IRQ: %d\n", irq);
		return irq ? irq : -EINVAL;
	}

	/* button.c 등의 다른 GPIO 드라이버와 GPIO 뱅크 IRQ를 공유. */
	ret = request_irq(irq, rotary_irq_handler, IRQF_SHARED,
			  "rotary_irq", &rotary_irq_cookie);
	if (ret) {
		pr_err("rotary: failed to request IRQ %d: %d\n", irq, ret);
		return ret;
	}

	return irq;
}

static void disable_gpio_events(void)
{
	/* 레지스터 매핑을 해제하기 전에 새 인터럽트를 막고 남은 이벤트를 삭제. */
	if (gpren0)
		*gpren0 &= ~(GPIO_CLK_MASK | GPIO_DT_MASK);
	if (gpfen0)
		*gpfen0 &= ~ROTARY_GPIO_MASK;
	if (gpeds0)
		*gpeds0 = ROTARY_GPIO_MASK;
}

static void unmap_gpio_registers(void)
{
	/* 초기화가 중간에 실패할 수 있으므로 각 레지스터 매핑을 개별 확인. */
	if (gpeds0)
		iounmap((void __iomem *)gpeds0);
	if (gplev0)
		iounmap((void __iomem *)gplev0);
	if (gpfen0)
		iounmap((void __iomem *)gpfen0);
	if (gpren0)
		iounmap((void __iomem *)gpren0);
	if (gpfsel1)
		iounmap((void __iomem *)gpfsel1);
	if (gpfsel0)
		iounmap((void __iomem *)gpfsel0);
}

static int __init rotary_init(void)
{
	unsigned int levels;
	int ret;

	rotary_major = register_chrdev(0, DEVICE_NAME, &rotary_fops);
	if (rotary_major < 0) {
		pr_err("rotary: failed to register character device: %d\n",
		       rotary_major);
		return rotary_major;
	}

	rotary_class = class_create(DEVICE_NAME);
	if (IS_ERR(rotary_class)) {
		ret = PTR_ERR(rotary_class);
		goto err_unregister_chrdev;
	}

	rotary_device = device_create(rotary_class, NULL,
				      MKDEV(rotary_major, 0), NULL,
				      DEVICE_NAME);
	if (IS_ERR(rotary_device)) {
		ret = PTR_ERR(rotary_device);
		goto err_destroy_class;
	}

	/* BCM2711의 핀 기능 선택, 입력 레벨, 에지 감지 레지스터를 매핑. */
	gpfsel0 = (uint32_t *)ioremap(GPIO_BASE_ADDR, 4);
	gpfsel1 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x04, 4);
	gplev0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x34, 4);
	gpeds0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x40, 4);
	gpren0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x4C, 4);
	gpfen0 = (uint32_t *)ioremap(GPIO_BASE_ADDR + 0x58, 4);
	if (!gpfsel0 || !gpfsel1 || !gplev0 || !gpeds0 || !gpren0 ||
	    !gpfen0) {
		pr_err("rotary: failed to map GPIO registers\n");
		ret = -ENOMEM;
		goto err_unmap_gpio;
	}

	/* GPIO 5/6은 GPFSEL0, GPIO 13은 GPFSEL1. 기능값 000은 입력 모드. */
	*gpfsel0 &= ~((7U << (GPIO_CLK * 3)) | (7U << (GPIO_DT * 3)));
	*gpfsel1 &= ~(7U << ((GPIO_SW - 10) * 3));

	/* 현재 핀 레벨로 디코더를 초기화해 모듈 시작 시의 상태를 회전으로 오인하지 않도록 설정. */
	levels = *gplev0;
	previous_state =
		(((levels & GPIO_CLK_MASK) != 0) << 1) |
		((levels & GPIO_DT_MASK) != 0);
	rotary_position = 0;
	last_switch_event =
		jiffies - msecs_to_jiffies(SW_DEBOUNCE_MS);
	sema_init(&event_semaphore, 0);

	/* 해당 핀의 에지 감지를 켜기 전에 인터럽트 핸들러를 등록. */
	rotary_irq = register_handler_gpio();
	if (rotary_irq < 0) {
		ret = rotary_irq;
		goto err_disable_gpio;
	}

	/* CLK/DT는 양쪽 에지를 디코딩, SW는 falling edge에서 눌림을 감지. */
	*gpeds0 = ROTARY_GPIO_MASK;
	*gpren0 |= GPIO_CLK_MASK | GPIO_DT_MASK;
	*gpfen0 |= ROTARY_GPIO_MASK;

	pr_info("rotary: /dev/%s ready (CLK=%d, DT=%d, SW=%d)\n",
		DEVICE_NAME, GPIO_CLK, GPIO_DT, GPIO_SW);
	return 0;

	/* 오류 라벨은 실패 지점까지 확보한 자원만 역순으로 해제. */
err_disable_gpio:
	disable_gpio_events();
err_unmap_gpio:
	unmap_gpio_registers();
	device_destroy(rotary_class, MKDEV(rotary_major, 0));
err_destroy_class:
	class_destroy(rotary_class);
err_unregister_chrdev:
	unregister_chrdev(rotary_major, DEVICE_NAME);
	return ret;
}

static void __exit rotary_exit(void)
{
	/* 공유 IRQ를 해제하기 전에 이 드라이버의 GPIO 인터럽트 발생을 중지. */
	disable_gpio_events();
	if (rotary_irq >= 0)
		free_irq(rotary_irq, &rotary_irq_cookie);
	unmap_gpio_registers();
	device_destroy(rotary_class, MKDEV(rotary_major, 0));
	class_destroy(rotary_class);
	unregister_chrdev(rotary_major, DEVICE_NAME);
	pr_info("rotary: /dev/%s removed\n", DEVICE_NAME);
}

module_init(rotary_init);
module_exit(rotary_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Rotary encoder input driver");