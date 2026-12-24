/*
 * GPUWIN LKPI - I2C adapters with bit-banged lines (DDC): i2c_bit_add_bus,
 * i2c_transfer and i2c_del_adapter for the struct i2c_adapter and
 * struct i2c_algo_bit_data of LKPIDEV.H. The bus protocol follows the
 * I2C specification as Linux i2c-algo-bit drives it: start, address with
 * the read bit, acknowledge after every byte, repeated start between
 * messages, no acknowledge after the last byte read, stop; SCL is waited
 * for when the slave stretches the clock (getscl), within the adapter's
 * timeout. Every transfer is retried adap->retries times when the
 * address is not acknowledged.
 *
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <linux/delay.h>
#include <linux/errno.h>

static int lkpi_bit_xfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num);

static u32 lkpi_bit_func(struct i2c_adapter *adap)
{
	(void)adap;
	return I2C_FUNC_I2C | I2C_FUNC_NOSTART | I2C_FUNC_SMBUS_EMUL | I2C_FUNC_PROTOCOL_MANGLING;
}

/* the algorithm of bit-banged adapters (Linux i2c-algo-bit's export) */
const struct i2c_algorithm i2c_bit_algo = { .master_xfer = lkpi_bit_xfer, .functionality = lkpi_bit_func };

struct lkpi_bit {
	struct i2c_algo_bit_data *a;
	int half;               /* half a clock period, microseconds */
	unsigned long timeout;  /* SCL stretch limit, jiffies */
};

static inline void lkpi_sda(struct lkpi_bit *b, int v)
{
	b->a->setsda(b->a->data, v);
}

static inline void lkpi_scl_lo(struct lkpi_bit *b)
{
	b->a->setscl(b->a->data, 0);
	udelay(b->half);
}

/* SCL high, waiting for a slave that holds it low */
static int lkpi_scl_hi(struct lkpi_bit *b)
{
	unsigned long start = jiffies;

	b->a->setscl(b->a->data, 1);
	if (b->a->getscl) {
		while (!b->a->getscl(b->a->data)) {
			if (time_after(jiffies, start + b->timeout))
				return -ETIMEDOUT;
			udelay(b->half);
		}
	}
	udelay(b->half);
	return 0;
}

static void lkpi_start(struct lkpi_bit *b)
{
	lkpi_sda(b, 0);
	udelay(b->half);
	lkpi_scl_lo(b);
}

static int lkpi_repstart(struct lkpi_bit *b)
{
	lkpi_sda(b, 1);
	if (lkpi_scl_hi(b))
		return -ETIMEDOUT;
	lkpi_start(b);
	return 0;
}

static void lkpi_stop(struct lkpi_bit *b)
{
	lkpi_sda(b, 0);
	lkpi_scl_hi(b);
	lkpi_sda(b, 1);
	udelay(b->half);
}

/* one byte out; 1 if acknowledged, 0 if not, < 0 on a bus error */
static int lkpi_outb(struct lkpi_bit *b, u8 c)
{
	int i, ack;

	for (i = 7; i >= 0; i--) {
		lkpi_sda(b, (c >> i) & 1);
		udelay((b->half + 1) / 2);
		if (lkpi_scl_hi(b))
			return -ETIMEDOUT;
		lkpi_scl_lo(b);
	}
	lkpi_sda(b, 1);
	if (lkpi_scl_hi(b))
		return -ETIMEDOUT;
	ack = !b->a->getsda(b->a->data);
	lkpi_scl_lo(b);
	return ack;
}

static int lkpi_inb(struct lkpi_bit *b, int ack)
{
	int i, c = 0;

	lkpi_sda(b, 1);
	for (i = 0; i < 8; i++) {
		if (lkpi_scl_hi(b))
			return -ETIMEDOUT;
		c = (c << 1) | (b->a->getsda(b->a->data) ? 1 : 0);
		b->a->setscl(b->a->data, 0);
		udelay(i == 7 ? b->half / 2 : b->half);
	}
	/* acknowledge every byte but the last */
	lkpi_sda(b, !ack);
	udelay((b->half + 1) / 2);
	if (lkpi_scl_hi(b))
		return -ETIMEDOUT;
	lkpi_scl_lo(b);
	lkpi_sda(b, 1);
	return c;
}

static int lkpi_address(struct lkpi_bit *b, struct i2c_adapter *adap, const struct i2c_msg *m)
{
	u8 addr = (m->addr << 1) | ((m->flags & I2C_M_RD) ? 1 : 0);
	int i, r = 0;

	for (i = 0; i <= adap->retries; i++) {
		r = lkpi_outb(b, addr);
		if (r != 0)
			break;
		lkpi_stop(b);
		udelay(b->half * 2);
		lkpi_start(b);
	}
	return r;
}

void i2c_lock_bus(struct i2c_adapter *adap, unsigned int flags)
{
	if (adap->lock_ops)
		adap->lock_ops->lock_bus(adap, flags);
	else
		mutex_lock(&adap->bus_lock);
}

int i2c_trylock_bus(struct i2c_adapter *adap, unsigned int flags)
{
	return adap->lock_ops ? adap->lock_ops->trylock_bus(adap, flags) : mutex_trylock(&adap->bus_lock);
}

void i2c_unlock_bus(struct i2c_adapter *adap, unsigned int flags)
{
	if (adap->lock_ops)
		adap->lock_ops->unlock_bus(adap, flags);
	else
		mutex_unlock(&adap->bus_lock);
}

/* a transfer through the adapter's algorithm, the bus already locked */
int __i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	if (!adap || !adap->algo || !adap->algo->master_xfer)
		return -EOPNOTSUPP;
	return adap->algo->master_xfer(adap, msgs, num);
}

int i2c_transfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	int r;

	if (!adap || !adap->algo)
		return -EINVAL;
	i2c_lock_bus(adap, I2C_LOCK_SEGMENT);
	r = __i2c_transfer(adap, msgs, num);
	i2c_unlock_bus(adap, I2C_LOCK_SEGMENT);
	return r;
}

int i2c_add_adapter(struct i2c_adapter *adap)
{
	mutex_init(&adap->bus_lock);
	if (!adap->retries)
		adap->retries = 3;
	return 0;
}

static int lkpi_bit_xfer(struct i2c_adapter *adap, struct i2c_msg *msgs, int num)
{
	struct lkpi_bit b;
	int i, j, r = 0;

	if (!adap || !adap->algo_data)
		return -EINVAL;
	b.a = adap->algo_data;
	b.half = b.a->udelay > 1 ? (b.a->udelay + 1) / 2 : 1;
	b.timeout = b.a->timeout > 0 ? (unsigned long)b.a->timeout : HZ / 10;
	if (b.a->pre_xfer) {
		r = b.a->pre_xfer(adap);
		if (r < 0)
			return r;
	}
	lkpi_start(&b);
	for (i = 0; i < num; i++) {
		struct i2c_msg *m = &msgs[i];

		if (i) {
			r = lkpi_repstart(&b);
			if (r)
				goto out;
		}
		r = lkpi_address(&b, adap, m);
		if (r <= 0) {
			r = r ? r : -ENXIO;
			goto out;
		}
		for (j = 0; j < m->len; j++) {
			if (m->flags & I2C_M_RD) {
				int c = lkpi_inb(&b, j < m->len - 1);

				if (c < 0) {
					r = c;
					goto out;
				}
				m->buf[j] = c;
			} else {
				int a = lkpi_outb(&b, m->buf[j]);

				if (a <= 0) {
					r = a ? a : -EIO;
					goto out;
				}
			}
		}
	}
	r = num;
out:
	lkpi_stop(&b);
	if (b.a->post_xfer)
		b.a->post_xfer(adap);
	return r;
}

int i2c_bit_add_bus(struct i2c_adapter *adap)
{
	struct i2c_algo_bit_data *a = adap->algo_data;

	if (!a || !a->setsda || !a->setscl || !a->getsda)
		return -EINVAL;
	adap->algo = &i2c_bit_algo;
	mutex_init(&adap->bus_lock);
	if (!adap->retries)
		adap->retries = 3;
	/* bus free: both lines released */
	a->setsda(a->data, 1);
	a->setscl(a->data, 1);
	return 0;
}

void i2c_del_adapter(struct i2c_adapter *adap)
{
	adap->algo = NULL;
}
