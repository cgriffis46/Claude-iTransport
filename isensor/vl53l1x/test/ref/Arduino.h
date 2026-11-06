/*
 * Stand-in for Arduino.h, enough for ST's stm32duino VL53L1X and VL53L4CD
 * classes and Pololu's VL53L0X library to compile and run on a PC against
 * a simulated chip (the ref tests only). The test defines refDelay(),
 * which moves the chip's clock on, and refMillis().
 */
#ifndef REF_ARDUINO_H_
#define REF_ARDUINO_H_

#include <stdint.h>
#include <stddef.h>
#include <string>
#include <string.h>
#include <math.h>

typedef uint8_t byte;
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1

typedef bool boolean;

void refDelay(uint32_t ms);
uint32_t refMillis();

inline void delay(uint32_t ms) { refDelay(ms); }
inline uint32_t millis() { return refMillis(); }
inline void pinMode(int, int) {}
inline void digitalWrite(int, int) {}

class String : public std::string {
public:
	String(const char* s) : std::string(s) {}
	String(const std::string& s) : std::string(s) {}
	template <typename T> explicit String(T v) : std::string(std::to_string(v)) {}
};
inline String operator+(const char* a, const String& b) { return String(std::string(a) + b); }

struct SerialStub { template <typename T> void println(const T&) {} template <typename T> void print(const T&) {} };
static SerialStub Serial;

#endif
