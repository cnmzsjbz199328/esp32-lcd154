#pragma once
#include <cstddef>
#include <cstdint>

constexpr int OUTPUT = 1;
constexpr int INPUT_PULLUP = 2;
constexpr int LOW = 0;
constexpr int HIGH = 1;
constexpr int ADC_11db = 3;

void pinMode(int, int);
void digitalWrite(int, int);
int digitalRead(int);
void analogSetPinAttenuation(int, int);
uint32_t analogReadMilliVolts(int);
void delay(unsigned long);
uint32_t micros();
void delayMicroseconds(uint32_t);
uint32_t ledcSetup(uint8_t, uint32_t, uint8_t);
void ledcAttachPin(uint8_t, uint8_t);
void ledcWrite(uint8_t, uint32_t);
uint32_t ledcRead(uint8_t);

struct BacklightTestSerial
{
    void printf(const char*, ...) {}
};
extern BacklightTestSerial Serial;
