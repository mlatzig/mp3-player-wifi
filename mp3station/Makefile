# MP3 board firmware (ATmega328P + STA013), GNU make.
#
# Usage:
#   make AVR_PREFIX=/path/to/avr-gcc/bin/     (leave AVR_PREFIX empty to use PATH; keep the trailing slash)
#   make flash [PROGRAMMER=usbasp] [PORT=usb]
#   make fuses
#   make clean

AVR_PREFIX ?=
PROGRAMMER ?= usbasp
PORT       ?= usb

MCU        := atmega328p
F_CPU      := 14745600
BAUD       := 921600

SRC_DIR    ?= src
INC_DIR    ?= include
BUILD_DIR  ?= build

CXX     := "$(AVR_PREFIX)avr-g++"
OBJCOPY := "$(AVR_PREFIX)avr-objcopy"
SIZE    := "$(AVR_PREFIX)avr-size"

# Same options as the original Atmel Studio Release configuration.
CXXFLAGS := -mmcu=$(MCU) -Os -Wall \
            -funsigned-char -funsigned-bitfields -fpack-struct -fshort-enums \
            -DNDEBUG -DF_CPU=$(F_CPU) -DBAUD=$(BAUD) \
            -I$(INC_DIR)
LDFLAGS  := -mmcu=$(MCU)
LDLIBS   := -lm

SRCS := $(wildcard $(SRC_DIR)/*.cpp)
OBJS := $(patsubst $(SRC_DIR)/%.cpp,$(BUILD_DIR)/%.o,$(SRCS))

.PHONY: all clean flash fuses

all: $(BUILD_DIR)/mp3station.elf $(BUILD_DIR)/mp3station.hex
	$(SIZE) --format=avr --mcu=$(MCU) $(BUILD_DIR)/mp3station.elf
	$(SIZE) $(BUILD_DIR)/mp3station.elf

$(BUILD_DIR):
	mkdir -p $(BUILD_DIR)

$(BUILD_DIR)/%.o: $(SRC_DIR)/%.cpp $(wildcard $(INC_DIR)/*.h) | $(BUILD_DIR)
	$(CXX) $(CXXFLAGS) -MMD -c $< -o $@

$(BUILD_DIR)/mp3station.elf: $(OBJS)
	$(CXX) $(LDFLAGS) $(OBJS) $(LDLIBS) -o $@

$(BUILD_DIR)/mp3station.hex: $(BUILD_DIR)/mp3station.elf
	$(OBJCOPY) -O ihex -R .eeprom -R .fuse -R .lock -R .signature $< $@

flash: $(BUILD_DIR)/mp3station.hex
	avrdude -c $(PROGRAMMER) -P $(PORT) -p m328p -B 10 -e -U flash:w:$(BUILD_DIR)/mp3station.hex:i

fuses:
	avrdude -c $(PROGRAMMER) -P $(PORT) -p m328p -B 10 -U lfuse:w:0xff:m -U hfuse:w:0xd1:m -U efuse:w:0xff:m

clean:
	rm -rf $(BUILD_DIR)

-include $(OBJS:.o=.d)
