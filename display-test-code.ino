// Screen test for the Waveshare ESP32-S3-Touch-LCD-7C.
// Types "Hello, world!" one character at a time, clears it, and repeats.
//
// Arduino IDE setup:
//   Boards Manager:  "esp32 by Espressif Systems" 3.3.5
//   Library Manager: "Adafruit GFX Library"
//   Tools > Board:            ESP32S3 Dev Module
//   Tools > PSRAM:            OPI PSRAM   (required)
//   Tools > Flash Mode:       QIO 80MHz
//   Tools > Flash Size:       32MB
//   Tools > USB CDC On Boot:  Enabled     (shows messages over USB)
//   Serial Monitor:           115200 baud

#include <Wire.h>
#include "lcd_display.h"

// Safe to edit.
constexpr char MESSAGE[] = "Hello, world!";
constexpr unsigned long TYPE_DELAY_MS = 150;    // Time between characters
constexpr unsigned long HOLD_MS = 1500;         // Time the full text stays up
constexpr unsigned long CLEAR_PAUSE_MS = 500;   // Empty screen before retyping

// The 7C's I2C pins, used to switch on the screen power and backlight.
constexpr int I2C_SDA = 47;
constexpr int I2C_SCL = 48;

bool screenReady = false;

void setup() {
  Serial.begin(115200);
  delay(1000);
  Serial.println("\n--- 7C Screen Test ---");

  if (!Wire.begin(I2C_SDA, I2C_SCL, 100000)) {
    Serial.println("ERROR: I2C initialization failed.");
    return;
  }
  // Prints the reason on Serial if the screen cannot start.
  screenReady = LcdDisplay::begin();
}

void loop() {
  if (!screenReady) {
    Serial.println("Screen test FAILED. Press reset to see the error again.");
    delay(2000);
    return;
  }

  LcdDisplay::clear();
  delay(CLEAR_PAUSE_MS);
  for (const char* c = MESSAGE; *c != '\0'; ++c) {
    LcdDisplay::printChar(*c);
    Serial.print(*c);
    delay(TYPE_DELAY_MS);
  }
  Serial.println();
  delay(HOLD_MS);
}
