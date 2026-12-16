BUILD ?= build
FGBL_SERVICE_CORE ?= third_party/fgbl-service-core
CORE := $(abspath $(patsubst ~/%,$(HOME)/%,$(FGBL_SERVICE_CORE)))

# Only the default location is a submodule. An override is a local source tree.
ifeq ($(origin FGBL_SERVICE_CORE),file)
CORE_PIN := $(shell git rev-parse --verify :./$(FGBL_SERVICE_CORE) 2>/dev/null)
CORE_HEAD := $(shell test -e $(FGBL_SERVICE_CORE)/.git && \
    git -C $(FGBL_SERVICE_CORE) rev-parse HEAD || echo missing)
endif

LZ4 = $(CORE)/third_party/lz4
CPPFLAGS += -Iinclude -I$(CORE)/include -I$(LZ4)

ARM_CC ?= arm-none-eabi-gcc
ARM_OBJCOPY ?= arm-none-eabi-objcopy
ARM_SIZE ?= arm-none-eabi-size
ARM_CFLAGS = -std=c11 -Os -Wall -Wextra -Werror -pedantic -mcpu=cortex-m7 -mthumb -mfloat-abi=soft -ffreestanding -fno-builtin -fno-unwind-tables -fno-asynchronous-unwind-tables -ffunction-sections -fdata-sections
ARM_LDFLAGS = -nostdlib -Wl,--gc-sections -Wl,--fatal-warnings -T linker/stm32h753_fgbl.ld
ARM_CPPFLAGS = $(CPPFLAGS) -isystem third_party/cmsis-device-h7 -isystem third_party/CMSIS_5
BEARSSL = third_party/bearssl
CRYPTO_INCLUDES = -I$(BEARSSL)/inc -I$(BEARSSL)/src
ARM_CPPFLAGS += $(CRYPTO_INCLUDES)
CRYPTO = src/region.c src/signature.c $(wildcard $(BEARSSL)/src/*/*.c)
HEADERS = $(wildcard include/openfgbl/*.h src/*.h $(CORE)/include/fgbl/*.h $(CORE)/src/*.h) $(LZ4)/lz4.h
ARM_DEPS = $(HEADERS) $(LZ4)/lz4.c $(wildcard third_party/*/*.h) linker/stm32h753_fgbl.ld Makefile
ARM_DEPS += $(wildcard $(BEARSSL)/inc/*.h $(BEARSSL)/src/*.h)
MODEL = src/boot_contract.c $(CORE)/src/storage.c $(CORE)/src/service.c
OTA = src/upgrade_file.c src/ota.c
PLATFORM_ARM = src/startup_stm32h753.S src/platform_stm32h753.c src/clocks_stm32h753.c src/supply_stm32h753.c src/boot_id.c
BLE = src/service_ble.c src/ble_uart.c src/ble_ncp.c src/ble_noise.c src/ble_random.c
SERVICE_ARM = src/flash_read.S src/service_flash.c src/flash_sector.c src/lz4_block.c $(CORE)/src/commands.c $(CORE)/src/fdcan.c $(CORE)/src/memory.c src/service_commands.c src/diagnostics.c src/service_fdcan.c $(BLE) src/nor_stm32h753.c src/storage_stm32h753.c

ARM_SOURCES = $(PLATFORM_ARM) $(SERVICE_ARM) $(OTA) $(CRYPTO) src/memory.c src/boot_main.c $(MODEL) $(BUILD)/public_keys.c

.PHONY: all config clean FORCE
all: $(BUILD)/openfgbl-image.bin

$(BUILD)/openfgbl-image.bin: $(BUILD)/openfgbl-boot.bin scripts/generate_fgbl_image.py
	python3 scripts/generate_fgbl_image.py $< $@

config:
	@python3 scripts/configure.py --show

# Recheck local settings and keys on every invocation, even after removals.
$(BUILD)/public_keys.c: scripts/configure.py FORCE
	mkdir -p $(BUILD)
	python3 $< $@

# The firmware and host tests share the same checkout. A switch invalidates
# both even if Make expanded the header list before the checkout existed.
CORE_DEPS := $(BUILD)/service-core.path
ifneq ($(CORE_PIN),$(CORE_HEAD))
.PHONY: checkout-service-core
CORE_FILES := $(filter $(CORE)/%,$(ARM_SOURCES) $(ARM_DEPS))
$(CORE_FILES): | checkout-service-core
CORE_DEPS += checkout-service-core

checkout-service-core:
	@python3 scripts/service_core.py checkout "$(FGBL_SERVICE_CORE)" "$(CORE_PIN)"
endif

# A build must use the same gitlink from dependency resolution to linking.
ifneq ($(filter update-service-core,$(MAKECMDGOALS)),)
ifneq ($(MAKECMDGOALS),update-service-core)
$(error Run make update-service-core separately)
endif
ifneq ($(origin FGBL_SERVICE_CORE),file)
$(error Unset FGBL_SERVICE_CORE before updating the submodule)
endif
endif

.PHONY: update-service-core
update-service-core:
	@python3 scripts/service_core.py update "$(FGBL_SERVICE_CORE)" "$(CORE_PIN)"

$(BUILD)/openfgbl-boot.elf: $(ARM_SOURCES) $(ARM_DEPS) $(CORE_DEPS)
	$(ARM_CC) $(ARM_CPPFLAGS) $(ARM_CFLAGS) $(ARM_LDFLAGS) -Wl,-Map,$(@:.elf=.map) $(ARM_SOURCES) -o $@

$(BUILD)/openfgbl-boot.bin: $(BUILD)/openfgbl-boot.elf
	@echo "BIN $@"
	@if [ "$$($(ARM_SIZE) -A $< | awk '$$1 == ".data" { print $$2 }')" = "0" ]; then \
		$(ARM_OBJCOPY) -O binary --gap-fill 0xff --remove-section=.data $< $@; \
	else \
		$(ARM_OBJCOPY) -O binary --gap-fill 0xff $< $@; \
	fi

# Rebuild when switching to a source tree with older timestamps.
CORE_ID := $(strip $(CORE) $(CORE_PIN))
$(BUILD)/service-core.path: FORCE
	@mkdir -p $(@D)
	@test "$$(cat $@ 2>/dev/null)" = "$(CORE_ID)" || printf '%s\n' "$(CORE_ID)" > $@

clean:
	@test -n "$(strip $(BUILD))" && test "$(abspath $(BUILD))" != /
	rm -f -- $(BUILD)/service-core.path $(BUILD)/public_keys.c $(BUILD)/openfgbl-image.bin \
	    $(addprefix $(BUILD)/openfgbl-boot.,bin elf map)
	@if test -d "$(BUILD)" && test -z "$$(ls -A -- "$(BUILD)")"; then rmdir -- "$(BUILD)"; fi
