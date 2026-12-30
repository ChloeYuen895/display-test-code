#ifndef LCD_DISPLAY_H
#define LCD_DISPLAY_H

// Live text screen for the Waveshare ESP32-S3-Touch-LCD-7C (800x480 RGB panel).
//
// The typing code only calls begin(), clear(), print() and printChar(). Those
// calls put characters in a queue and return at once. A separate task on core 0
// does all the drawing, so the screen does not slow down the typing on core 1.

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Fonts/FreeMonoBold18pt7b.h>

#if !defined(ESP_ARDUINO_VERSION) || ESP_ARDUINO_VERSION < ESP_ARDUINO_VERSION_VAL(3, 1, 0)
#error "Install 'esp32 by Espressif Systems' 3.3.5 in Boards Manager."
#endif
#ifndef BOARD_HAS_PSRAM
#error "Set Tools > PSRAM to 'OPI PSRAM'. The screen cannot start without it."
#endif

#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"

namespace LcdDisplay {

// ---------------------------------------------------------------------------
// Look and feel: safe to edit.
// ---------------------------------------------------------------------------

// Converts normal 0-255 red, green, blue values to the screen's format.
constexpr uint16_t rgb(uint8_t r, uint8_t g, uint8_t b) {
  return ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3);
}

constexpr uint16_t BACKGROUND_COLOR = rgb(12, 16, 28);
constexpr uint16_t TEXT_COLOR = rgb(240, 236, 224);
constexpr uint16_t CURSOR_COLOR = rgb(255, 176, 0);

// The font must be monospaced. If you change it, update the three sizes below.
const GFXfont* const TEXT_FONT = &FreeMonoBold18pt7b;
constexpr int CHAR_WIDTH = 21;    // xAdvance in the font file
constexpr int LINE_HEIGHT = 35;   // yAdvance in the font file
constexpr int BASELINE = 25;      // Distance from line top to letter bottoms

// Smallest gap between the text and the screen edges, in pixels.
constexpr int MIN_MARGIN_X = 8;
constexpr int MIN_MARGIN_Y = 8;

// ---------------------------------------------------------------------------
// Hardware: values from Waveshare's 03_LCD example. Do not edit.
// ---------------------------------------------------------------------------

constexpr int SCREEN_WIDTH_PX = 800;
constexpr int SCREEN_HEIGHT_PX = 480;
constexpr uint32_t PIXEL_CLOCK_HZ = 16 * 1000 * 1000;
constexpr int PIN_VSYNC = 3;
constexpr int PIN_HSYNC = 46;
constexpr int PIN_DE = 5;
constexpr int PIN_PCLK = 7;
constexpr int PIN_DATA[16] = {
  14, 38, 18, 17, 10,     // Blue  B3-B7
  39, 0, 45, 9, 8, 21,    // Green G2-G7
  1, 2, 42, 41, 40        // Red   R3-R7
};

// I/O expander that controls the backlight and reset lines.
constexpr uint8_t EXPANDER_ADDRESS = 0x24;
constexpr uint8_t EXPANDER_REG_MODE = 0x02;    // Bit = 1: output
constexpr uint8_t EXPANDER_REG_OUTPUT = 0x03;
constexpr uint16_t EXIO_LCD_RESET = 1 << 0;
constexpr uint16_t EXIO_TOUCH_RESET = 1 << 1;
constexpr uint16_t EXIO_BACKLIGHT = 1 << 2;
constexpr uint16_t EXIO_SPEAKER = 1 << 3;
constexpr uint16_t EXIO_SD_CS = 1 << 4;
constexpr uint16_t EXIO_LCD_POWER = 1 << 5;
constexpr uint16_t EXIO_STATUS_LED = 1 << 6;
// Only the on-board functions are outputs; the screw-terminal I/O stays input.
constexpr uint16_t EXPANDER_OUTPUTS =
    EXIO_LCD_RESET | EXIO_TOUCH_RESET | EXIO_BACKLIGHT | EXIO_SPEAKER |
    EXIO_SD_CS | EXIO_LCD_POWER | EXIO_STATUS_LED;
// Panel powered and out of reset, SD card deselected, speaker and LED off.
constexpr uint16_t EXPANDER_ON =
    EXIO_LCD_RESET | EXIO_TOUCH_RESET | EXIO_SD_CS | EXIO_LCD_POWER;

// ---------------------------------------------------------------------------
// Text layout
// ---------------------------------------------------------------------------

constexpr int COLUMNS = (SCREEN_WIDTH_PX - 2 * MIN_MARGIN_X) / CHAR_WIDTH;
constexpr int ROWS = (SCREEN_HEIGHT_PX - 2 * MIN_MARGIN_Y) / LINE_HEIGHT;
constexpr int LEFT = (SCREEN_WIDTH_PX - COLUMNS * CHAR_WIDTH) / 2;
constexpr int TOP = (SCREEN_HEIGHT_PX - ROWS * LINE_HEIGHT) / 2;

constexpr char CLEAR_COMMAND = '\f';
constexpr size_t QUEUE_LENGTH = 1024;

// Everything below is used only by the display task once it has started.
static char textGrid[ROWS][COLUMNS];
static bool rowChanged[ROWS];
static int cursorRow = 0;
static int cursorColumn = 0;
// A space landed exactly past the right edge: start a new line at the next
// letter without carrying the finished word down.
static bool wrapPending = false;

static esp_lcd_panel_handle_t panel = nullptr;
static GFXcanvas16* rowCanvas = nullptr;
static QueueHandle_t textQueue = nullptr;
static SemaphoreHandle_t startupDone = nullptr;
static volatile bool startupOk = false;
static bool ready = false;

static void clearGrid() {
  memset(textGrid, ' ', sizeof(textGrid));
  for (bool& changed : rowChanged) {
    changed = true;
  }
  cursorRow = 0;
  cursorColumn = 0;
  wrapPending = false;
}

static void newLine() {
  rowChanged[cursorRow] = true;   // Erases the cursor from the old line.
  cursorColumn = 0;
  wrapPending = false;
  if (cursorRow < ROWS - 1) {
    ++cursorRow;
  } else {
    memmove(textGrid[0], textGrid[1], (ROWS - 1) * COLUMNS);
    memset(textGrid[ROWS - 1], ' ', COLUMNS);
    for (bool& changed : rowChanged) {
      changed = true;
    }
  }
  rowChanged[cursorRow] = true;
}

// The line is full in the middle of a word: move that word to the next line.
static void wrapCurrentWord() {
  char* line = textGrid[cursorRow];
  int wordStart = COLUMNS;
  while (wordStart > 0 && line[wordStart - 1] != ' ') {
    --wordStart;
  }
  char word[COLUMNS];
  int length = 0;
  if (wordStart > 0) {   // A word as wide as the screen is split instead.
    length = COLUMNS - wordStart;
    memcpy(word, line + wordStart, length);
    memset(line + wordStart, ' ', length);
  }
  newLine();
  memcpy(textGrid[cursorRow], word, length);
  cursorColumn = length;
}

static void addToGrid(char c) {
  if (c == CLEAR_COMMAND) {
    clearGrid();
    return;
  }
  if (c == '\n') {
    newLine();
    return;
  }
  if (c < 0x20 || c > 0x7E) {
    return;   // Not in the font.
  }
  if (cursorColumn == COLUMNS) {
    if (c == ' ') {
      wrapPending = true;
      return;
    }
    if (wrapPending) {
      newLine();
    } else {
      wrapCurrentWord();
    }
  }
  textGrid[cursorRow][cursorColumn++] = c;
  rowChanged[cursorRow] = true;
}

static void drawRow(int row) {
  rowCanvas->fillScreen(BACKGROUND_COLOR);
  for (int column = 0; column < COLUMNS; ++column) {
    const char c = textGrid[row][column];
    if (c != ' ') {
      rowCanvas->setCursor(LEFT + column * CHAR_WIDTH, BASELINE);
      rowCanvas->write(static_cast<uint8_t>(c));
    }
  }
  if (row == cursorRow && cursorColumn < COLUMNS) {
    rowCanvas->fillRect(LEFT + cursorColumn * CHAR_WIDTH + 2, 3,
                        CHAR_WIDTH - 4, LINE_HEIGHT - 8, CURSOR_COLOR);
  }
  const int y = TOP + row * LINE_HEIGHT;
  esp_lcd_panel_draw_bitmap(panel, 0, y, SCREEN_WIDTH_PX, y + LINE_HEIGHT,
                            rowCanvas->getBuffer());
}

static void drawChangedRows() {
  for (int row = 0; row < ROWS; ++row) {
    if (rowChanged[row]) {
      rowChanged[row] = false;
      drawRow(row);
    }
  }
}

static bool startPanel() {
  esp_lcd_rgb_panel_config_t config = {};
  config.clk_src = LCD_CLK_SRC_DEFAULT;
  config.timings.pclk_hz = PIXEL_CLOCK_HZ;
  config.timings.h_res = SCREEN_WIDTH_PX;
  config.timings.v_res = SCREEN_HEIGHT_PX;
  config.timings.hsync_pulse_width = 4;
  config.timings.hsync_back_porch = 8;
  config.timings.hsync_front_porch = 8;
  config.timings.vsync_pulse_width = 4;
  config.timings.vsync_back_porch = 8;
  config.timings.vsync_front_porch = 8;
  config.timings.flags.pclk_active_neg = 1;
  config.data_width = 16;
  config.bits_per_pixel = 16;
  config.num_fbs = 1;
  config.bounce_buffer_size_px = SCREEN_WIDTH_PX * 10;
  config.dma_burst_size = 64;
  config.hsync_gpio_num = PIN_HSYNC;
  config.vsync_gpio_num = PIN_VSYNC;
  config.de_gpio_num = PIN_DE;
  config.pclk_gpio_num = PIN_PCLK;
  config.disp_gpio_num = -1;
  for (int i = 0; i < 16; ++i) {
    config.data_gpio_nums[i] = PIN_DATA[i];
  }
  config.flags.fb_in_psram = 1;

  if (esp_lcd_new_rgb_panel(&config, &panel) != ESP_OK) {
    return false;
  }
  if (esp_lcd_panel_reset(panel) != ESP_OK ||
      esp_lcd_panel_init(panel) != ESP_OK) {
    return false;
  }

  rowCanvas = new GFXcanvas16(SCREEN_WIDTH_PX, LINE_HEIGHT);
  if (rowCanvas == nullptr || rowCanvas->getBuffer() == nullptr) {
    return false;
  }
  rowCanvas->setFont(TEXT_FONT);
  rowCanvas->setTextColor(TEXT_COLOR);
  rowCanvas->setTextWrap(false);

  // Paint the whole screen, including the margins, before the backlight is on.
  rowCanvas->fillScreen(BACKGROUND_COLOR);
  for (int y = 0; y < SCREEN_HEIGHT_PX; y += LINE_HEIGHT) {
    esp_lcd_panel_draw_bitmap(panel, 0, y, SCREEN_WIDTH_PX,
                              min(y + LINE_HEIGHT, SCREEN_HEIGHT_PX),
                              rowCanvas->getBuffer());
  }
  clearGrid();
  drawChangedRows();
  return true;
}

static void displayTask(void*) {
  // Starting the panel here keeps its interrupts on core 0, away from typing.
  startupOk = startPanel();
  const bool ok = startupOk;
  xSemaphoreGive(startupDone);
  if (!ok) {
    vTaskDelete(nullptr);
    return;
  }
  char c;
  while (true) {
    xQueueReceive(textQueue, &c, portMAX_DELAY);
    do {
      addToGrid(c);
    } while (xQueueReceive(textQueue, &c, 0) == pdTRUE);
    drawChangedRows();
  }
}

static bool writeExpander(uint8_t reg, uint16_t value) {
  Wire.beginTransmission(EXPANDER_ADDRESS);
  Wire.write(reg);
  Wire.write(static_cast<uint8_t>(value & 0xFF));
  Wire.write(static_cast<uint8_t>(value >> 8));
  return Wire.endTransmission() == 0;
}

// ---------------------------------------------------------------------------
// Used by the typing sketch
// ---------------------------------------------------------------------------

// Call once, after Wire.begin(). Returns false (and explains why on Serial) if
// the screen could not start; the other functions then do nothing.
inline bool begin() {
  if (!writeExpander(EXPANDER_REG_MODE, EXPANDER_OUTPUTS) ||
      !writeExpander(EXPANDER_REG_OUTPUT, EXPANDER_ON)) {
    Serial.println("ERROR: Screen I/O expander (0x24) not found. Is this the 7C board?");
    return false;
  }
  delay(100);   // Let the panel power settle.

  textQueue = xQueueCreate(QUEUE_LENGTH, sizeof(char));
  startupDone = xSemaphoreCreateBinary();
  if (textQueue == nullptr || startupDone == nullptr ||
      xTaskCreatePinnedToCore(displayTask, "display", 8192, nullptr, 1,
                              nullptr, 0) != pdPASS) {
    Serial.println("ERROR: Not enough memory to start the screen.");
    return false;
  }
  xSemaphoreTake(startupDone, portMAX_DELAY);
  if (!startupOk) {
    Serial.println("ERROR: Screen failed to start. Check Tools > PSRAM is 'OPI PSRAM'.");
    return false;
  }
  if (!writeExpander(EXPANDER_REG_OUTPUT, EXPANDER_ON | EXIO_BACKLIGHT)) {
    Serial.println("ERROR: Could not switch on the screen backlight.");
    return false;
  }
  ready = true;
  return true;
}

inline void printChar(char c) {
  if (ready) {
    xQueueSend(textQueue, &c, 0);   // Never waits, so typing is never held up.
  }
}

inline void print(const char* text) {
  for (; *text != '\0'; ++text) {
    printChar(*text);
  }
}

inline void clear() {
  printChar(CLEAR_COMMAND);
}

} // namespace LcdDisplay

#endif // LCD_DISPLAY_H
