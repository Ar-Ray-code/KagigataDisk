# Host build of the key's protocol and crypto code (sim.c), plus the CBOR
# unit test. Needs a C compiler and pico-sdk's Mbed TLS (PICO_SDK_PATH).
#   make -C example/004/kagigatadisk_pqc_bench/test/host        # -> build/kgfido_sim, build/cbor_test
#   ./tools/kgfido.py --sim example/004/kagigatadisk_pqc_bench/test/host/build/kgfido_sim test
PICO_SDK_PATH ?= $(HOME)/pico/pico-sdk
MBEDTLS := $(PICO_SDK_PATH)/lib/mbedtls
SRC := ../../src
MLDSA := ../../third_party/mldsa-native/mldsa
BUILD ?= build

CC ?= cc
CFLAGS ?= -O2 -g
override CFLAGS += -std=c11 -D_GNU_SOURCE -Istub -I$(SRC) -I$(MLDSA) -I$(MBEDTLS)/include \
          -DMBEDTLS_CONFIG_FILE='"mbedtls_config.h"' -DMLD_CONFIG_FILE='"mldsa_config.h"'
WARN := -Wall -Wextra -Werror

FW := ctap2.c credalg.c cbor.c crypto.c pqc.c selftest.c bench.c store.c
MBEDTLS_SRC := $(wildcard $(MBEDTLS)/library/*.c)

all: $(BUILD)/kgfido_sim $(BUILD)/cbor_test

$(BUILD)/fw/%.o: $(SRC)/%.c | $(BUILD)/fw
	$(CC) $(CFLAGS) $(WARN) -c $< -o $@
$(BUILD)/fw/mldsa_build.o: $(SRC)/mldsa_build.c | $(BUILD)/fw
	$(CC) $(CFLAGS) -c $< -o $@
$(BUILD)/fw/sim.o: sim.c | $(BUILD)/fw
	$(CC) $(CFLAGS) $(WARN) -c $< -o $@
$(BUILD)/mbedtls/%.o: $(MBEDTLS)/library/%.c | $(BUILD)/mbedtls
	$(CC) $(CFLAGS) -w -c $< -o $@

MBEDTLS_OBJ := $(patsubst $(MBEDTLS)/library/%.c,$(BUILD)/mbedtls/%.o,$(MBEDTLS_SRC))
FW_OBJ := $(patsubst %.c,$(BUILD)/fw/%.o,$(FW)) $(BUILD)/fw/mldsa_build.o $(BUILD)/fw/sim.o

$(BUILD)/kgfido_sim: $(FW_OBJ) $(MBEDTLS_OBJ)
	$(CC) $(CFLAGS) $^ -o $@

$(BUILD)/cbor_test: cbor_test.c $(SRC)/cbor.c | $(BUILD)
	$(CC) $(CFLAGS) $(WARN) $^ -o $@

$(BUILD) $(BUILD)/fw $(BUILD)/mbedtls:
	mkdir -p $@

test: all
	$(BUILD)/cbor_test

clean:
	rm -rf $(BUILD)

.PHONY: all test clean
