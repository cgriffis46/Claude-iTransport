/*
 * ZephyrSx126xPins.h
 *
 *  An SX126x's pins (sx126::iPins) on Zephyr's GPIO API, from the
 *  devicetree, and DIO1's interrupt:
 *
 *      #define LORA DT_NODELABEL(lora)
 *      static const gpio_dt_spec busy  = GPIO_DT_SPEC_GET(LORA, busy_gpios);
 *      static const gpio_dt_spec reset = GPIO_DT_SPEC_GET(LORA, reset_gpios);
 *      static const gpio_dt_spec dio1  = GPIO_DT_SPEC_GET(LORA, dio1_gpios);
 *      static ZephyrSx126xPins pins(&busy, &reset, &dio1);
 *      ...
 *      pins.begin(onDio1, &radio);   // from the radio's thread, before main()
 *
 *  NRESET is open drain and active low on the chip; give its spec as the
 *  devicetree does (GPIO_ACTIVE_LOW), and reset(true) drives it low.
 *  power: an optional pin driven active (on) by begin() and left so, for
 *  boards that switch the radio's or the antenna switch's supply (the
 *  RAK4631's P1.05: MeshCore and RAK's SX126x-Arduino drive it high).
 *  rxEnable/txEnable: optional RF switch pins for boards whose switch
 *  isn't driven by DIO2; active in RX / TX, both off otherwise.
 *
 *  The DIO1 callback runs in the GPIO interrupt: call the radio's
 *  onDio1(k_uptime_get_32()) there (it only stamps the time and wakes
 *  the thread). Every spec must outlive this object.
 *
 *  Checked by compiling against Zephyr v4.4.2 for the RAK4631; not run
 *  on hardware.
 */

#ifndef ZEPHYR_SX126X_PINS_H_
#define ZEPHYR_SX126X_PINS_H_

#include <zephyr/kernel.h>
#include <zephyr/drivers/gpio.h>
#include "sx126x.h"

class ZephyrSx126xPins : public sx126::iPins {
public:
	ZephyrSx126xPins(const struct gpio_dt_spec* busy, const struct gpio_dt_spec* reset,
	                 const struct gpio_dt_spec* dio1, const struct gpio_dt_spec* power = nullptr,
	                 const struct gpio_dt_spec* rxEnable = nullptr, const struct gpio_dt_spec* txEnable = nullptr)
		: _busy(busy), _reset(reset), _dio1(dio1), _power(power), _rxEn(rxEnable), _txEn(txEnable) {}

	// Configures the pins (NRESET released, the RF switch off, power on)
	// and DIO1's rising edge interrupt. 0, or a negative errno.
	int begin(void (*onDio1)(void* ctx), void* ctx) {
		_onDio1 = onDio1;
		_ctx = ctx;
		if (!gpio_is_ready_dt(_busy)) return -ENODEV;
		int rc = gpio_pin_configure_dt(_busy, GPIO_INPUT);
		if (rc == 0 && _reset) rc = gpio_pin_configure_dt(_reset, GPIO_OUTPUT_INACTIVE);
		if (rc == 0 && _power) rc = gpio_pin_configure_dt(_power, GPIO_OUTPUT_ACTIVE);
		if (rc == 0 && _rxEn) rc = gpio_pin_configure_dt(_rxEn, GPIO_OUTPUT_INACTIVE);
		if (rc == 0 && _txEn) rc = gpio_pin_configure_dt(_txEn, GPIO_OUTPUT_INACTIVE);
		if (rc == 0 && _dio1) {
			rc = gpio_pin_configure_dt(_dio1, GPIO_INPUT);
			if (rc == 0) {
				_cb.self = this;
				gpio_init_callback(&_cb.cb, &ZephyrSx126xPins::isr, BIT(_dio1->pin));
				rc = gpio_add_callback(_dio1->port, &_cb.cb);
			}
			if (rc == 0) rc = gpio_pin_interrupt_configure_dt(_dio1, GPIO_INT_EDGE_TO_ACTIVE);
		}
		return rc;
	}

	bool busy() const override { return gpio_pin_get_dt(_busy) > 0; }
	bool canReset() const override { return _reset != nullptr; }
	void reset(bool asserted) override { if (_reset) gpio_pin_set_dt(_reset, asserted ? 1 : 0); }
	void rfSwitch(RfPath p) override {
		if (_rxEn) gpio_pin_set_dt(_rxEn, p == RfPath::Rx ? 1 : 0);
		if (_txEn) gpio_pin_set_dt(_txEn, p == RfPath::Tx ? 1 : 0);
	}

private:
	// The callback struct with a way back to this object.
	struct Cb { struct gpio_callback cb; ZephyrSx126xPins* self; };

	static void isr(const struct device* port, struct gpio_callback* cb, uint32_t pins) {
		(void)port;
		(void)pins;
		ZephyrSx126xPins* self = CONTAINER_OF(cb, Cb, cb)->self;
		if (self->_onDio1) self->_onDio1(self->_ctx);
	}

	const struct gpio_dt_spec* _busy;
	const struct gpio_dt_spec* _reset;
	const struct gpio_dt_spec* _dio1;
	const struct gpio_dt_spec* _power;
	const struct gpio_dt_spec* _rxEn;
	const struct gpio_dt_spec* _txEn;
	Cb _cb;
	void (*_onDio1)(void*) = nullptr;
	void* _ctx = nullptr;
};

#endif /* ZEPHYR_SX126X_PINS_H_ */
