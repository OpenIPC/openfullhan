#include "vou_osal.h"

#if defined(__KERNEL__)

uint64_t get_timestamp(void)
{
	struct timespec ts;
	ktime_get_ts(&ts);
	return 1000000000ULL * ts.tv_sec + ts.tv_nsec;
}

#elif defined(X86_PC)

uint32_t readl(void *addr)
{
	return 0x0;
}

void writel(uint32_t value, void *addr)
{
	printf("0x%08x = 0x%08x\n", (uint32_t)addr, value);
}

uint16_t readw(void *addr)
{
	return 0x0;
}

void writew(uint16_t value, void *addr)
{
	printf("0x%08x = 0x%04x\n", (uint32_t)addr, value);
}

uint8_t readb(void *addr)
{
	return 0x0;
}

void writeb(uint8_t value, void *addr)
{
	printf("0x%08x = 0x%02x\n", (uint32_t)addr, value);
}

void vou_i2c_write(uint8_t dev_addr, i2c_reg_t *i2c_regs_p, size_t cnt)
{
	int i;
	printf("i2c reg items cnt = %zu, dev add = 0x%x\n", cnt, dev_addr);
	for ( i = 0; i < cnt; i++ ) {
		printf("[0x%02x] = 0x%02x\n", i2c_regs_p->addr, i2c_regs_p->value);
		i2c_regs_p++;
	}
}

void* worker(void *arg)
{
	struct work_struct *work = (struct work_struct*)arg;
	while (1) {
		ASSERT(0 == pthread_mutex_lock(&work->mutex));
		if ( !work->run ) {
			pthread_cond_wait(&work->cond, &work->mutex);
		}
		work->run = false;
		ASSERT(0 == pthread_mutex_unlock(&work->mutex));
		(*work->func)(work);
	}
	pthread_exit((void*)0);
}

void _init_work(struct work_struct *work, work_func_t func, char *name)
{
	work->run = false;
	work->func = func;
	pthread_mutex_init(&work->mutex, NULL);
	pthread_cond_init(&work->cond, NULL);
	pthread_create(&work->tid, NULL, worker, work);
    pthread_setname_np(work->tid, name);
}

bool schedule_work(struct work_struct *work)
{
	ASSERT(0 == pthread_mutex_lock(&work->mutex));
	work->run = true;
	pthread_cond_signal(&work->cond);
	ASSERT(0 == pthread_mutex_unlock(&work->mutex));
	return true;
}

int mutex_init(struct mutex *lock)
{
	return pthread_mutex_init(&lock->native, NULL);
}

int mutex_destroy(struct mutex *lock)
{
	return pthread_mutex_destroy(&lock->native);
}

int mutex_lock(struct mutex *lock)
{
	return pthread_mutex_lock(&lock->native);
}

int mutex_unlock(struct mutex *lock)
{
	return pthread_mutex_unlock(&lock->native);
}

void sema_init(struct semaphore *sem, int val)
{
	pthread_mutex_init(&sem->native, NULL);
}

int down(struct semaphore *sem)
{
	pthread_mutex_lock(&sem->native);
	return 0;
}

void up(struct semaphore *sem)
{
	pthread_mutex_unlock(&sem->native);
}

int spin_lock_init(spinlock_t *lock)
{
	return pthread_mutex_init(&lock->native, NULL);
}

int spin_lock_bh(spinlock_t *lock)
{
	return pthread_mutex_lock(&lock->native);
}

int spin_unlock_bh(spinlock_t *lock)
{
	return pthread_mutex_unlock(&lock->native);
}

#elif defined(MINICODE)

uint32_t readl(void *addr)
{
	uint32_t value = 0;
	//printf("[0x%08x]: 0x%08x\n", (uint32_t)addr, value);
	value = *(volatile uint32_t*)addr;
	return value;
}

void writel(uint32_t value, void *addr)
{
	//printf("0x%08x = 0x%08x\n", (uint32_t)addr, value);
	//printf("data.set sd:0x%08x %%le %%long 0x%04x\n", addr, value);
	*(uint32_t*)addr = value;
}

uint16_t readw(void *addr)
{
	uint16_t value = 0;
	//printf("[0x%08x]: 0x%04x\n", (uint32_t)addr, value);
	value = *(volatile uint16_t*)addr;
	return value;
}

void writew(uint16_t value, void *addr)
{
	//printf("0x%08x = 0x%04x\n", (uint32_t)addr, value);
	//printf("data.set sd:0x%08x %%le %%word 0x%04x\n", addr, value);
	*(uint16_t*)addr = value;
}

uint8_t readb(void *addr)
{
	uint8_t value = 0;
	//printf("[0x%08x]: 0x%02x\n", (uint32_t)addr, value);
	value = *(volatile uint8_t*)addr;
	return value;
}

void writeb(uint8_t value, void *addr)
{
	//printf("0x%08x = 0x%02x\n", (uint32_t)addr, value);
	//printf("data.set sd:0x%08x %%le %%byte 0x%02x\n", addr, value);
	*(uint8_t*)addr = value;
}

uint32_t get_random_int()
{
	typedef union {
		uint32_t dword;
		struct {
			uint8_t byte[4];
		};
	} vol_t;

	vol_t vol;
    vol.dword = readl(REG_SYS_TIMER_BASE + 0x4);

	return ((uint32_t)vol.byte[0] + vol.byte[1] + vol.byte[2] + vol.byte[3]) * ( 61 + vol.byte[0] ) * ( 47 + vol.byte[3]);
}

#endif

void writelb(uint32_t value, void *addr, uint32_t start, uint32_t bit)
{
	// 32bits n =32; 0xFFFFFFFF >> n; causes error
	uint32_t region = (0xFFFFFFFFU << ( start + bit )) | (0xFFFFFFFFULL >> ( 32 - start ));
//	printf("&tmp=data.long(sd:0x%08x)\n", addr);
//	printf("&tmp=&tmp&0x%08x\n", region);
//	printf("&tmp=&tmp|0x%08x\n", (~region) & (value << start));
//	printf("data.set sd:0x%08x %%le %%long &tmp\n", addr);
	uint32_t tmp = readl(addr);
	tmp &= region;
	tmp |= (~region) & (value << start);
	writel(tmp, addr);
}

uint32_t vou_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->base + base_addr + offset);
}

void vou_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value)
{
	writel(value, regbase->base + base_addr + offset);
}

uint32_t topapb_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->topapb + base_addr + offset);
}

void topapb_write_register_bit(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value, uint32_t start, uint32_t bit)
{
	writelb(value, regbase->topapb + base_addr + offset, start, bit);
}

uint32_t topclk_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->topclk + base_addr + offset);
}

void topclk_write_register_bit(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value, uint32_t start, uint32_t bit)
{
	writelb(value, regbase->topclk + base_addr + offset, start, bit);
}

uint32_t analog_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->analog + base_addr + offset);
}

void analog_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value)
{
	writel(value, regbase->analog + base_addr + offset);
}

uint32_t cvbs_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->cvbs + base_addr + offset);
}

void cvbs_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value)
{
	writel(value, regbase->cvbs + base_addr + offset);
}

uint32_t apb_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->vioapb + base_addr + offset);
}

void apb_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint32_t value)
{
	writel(value, regbase->vioapb + base_addr + offset);
}

uint8_t hdmi_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readb(regbase->hdmi + base_addr + offset);
}

void hdmi_write_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset, uint8_t value)
{
	writeb(value, regbase->hdmi + base_addr + offset);
	return;
}

uint32_t qos_read_register(vou_reg_base_t *regbase, uint32_t base_addr, uint32_t offset)
{
	return readl(regbase->qos + base_addr + offset);
}
