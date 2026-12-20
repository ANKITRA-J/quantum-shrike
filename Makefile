SHELL := /bin/sh
CXX ?= clang++
CXXFLAGS := -std=c++17 -O2 -Wall -Wextra -Werror -Icommon -Iref
PYTHON ?= python3

FORGE_FLOW := third_party/forgefpga-flow
PCF := fpga/constraints/shrike_fi.pcf
BUILD_DIR := build
export ENGINE ?= native
export PATH := $(CURDIR)/scripts/bin:$(PATH)

QUANTUM_SRCS := \
	fpga/rtl/common/slg_pll_40m.v \
	fpga/rtl/common/spi_slave_if.v \
	fpga/rtl/quantum/clifford_alu.v \
	fpga/rtl/quantum/bram_pingpong.v \
	fpga/rtl/quantum/sqc_quantum_top.v

MLKEM_SRCS := \
	fpga/rtl/common/slg_pll_40m.v \
	fpga/rtl/common/spi_slave_if.v \
	fpga/rtl/mlkem/modmul_3329.v \
	fpga/rtl/mlkem/sqc_mlkem_top.v

.PHONY: all test test-ref test-host sim-local setup-fpga sim-csd sim-modmul sim-quantum \
        bitstream-quantum bitstream-mlkem bitstreams fw-build clean

all: test

test: test-ref test-host test-acvp test-js

.PHONY: test-acvp test-js site report
test-acvp:
	@mkdir -p ref/build
	$(CXX) $(CXXFLAGS) ref/test_acvp.cpp -o ref/build/test_acvp
	gzip -dc ref/acvp.txt.gz | ./ref/build/test_acvp

test-js:
	node --test host/tests/engine.test.cjs

site:
	$(PYTHON) scripts/build_site.py

report:
	$(PYTHON) scripts/report.py

sim-local:
	@mkdir -p $(BUILD_DIR)/sim_local
	iverilog -g2005 -Wall -o $(BUILD_DIR)/sim_local/csd.vvp fpga/rtl/quantum/csd_inv_sqrt2.v fpga/tb/csd_inv_sqrt2_tb.v
	vvp $(BUILD_DIR)/sim_local/csd.vvp
	iverilog -g2005 -Wall -o $(BUILD_DIR)/sim_local/modmul.vvp fpga/rtl/mlkem/modmul_3329.v fpga/tb/modmul_3329_tb.v
	vvp $(BUILD_DIR)/sim_local/modmul.vvp
	iverilog -g2005 -Wall -l "$(shell yosys-config --datdir)/xilinx/cells_sim.v" -o $(BUILD_DIR)/sim_local/quantum.vvp $(QUANTUM_SRCS) fpga/tb/slg_pll_sim.v fpga/tb/sqc_quantum_tb.v
	vvp $(BUILD_DIR)/sim_local/quantum.vvp
	iverilog -g2005 -Wall -o $(BUILD_DIR)/sim_local/mlkem.vvp $(MLKEM_SRCS) fpga/tb/slg_pll_sim.v fpga/tb/sqc_mlkem_tb.v
	vvp $(BUILD_DIR)/sim_local/mlkem.vvp

test-ref:
	@mkdir -p ref/build
	$(CXX) $(CXXFLAGS) ref/test_quantum_ref.cpp -o ref/build/test_quantum_ref
	$(CXX) $(CXXFLAGS) ref/test_mlkem_ref.cpp -o ref/build/test_mlkem_ref
	./ref/build/test_quantum_ref
	./ref/build/test_mlkem_ref

test-host:
	$(PYTHON) -m unittest discover -s host/tests -v

setup-fpga:
	@if [ ! -d "$(FORGE_FLOW)" ]; then \
		mkdir -p third_party && \
		git clone https://github.com/Project-Inkwell/forgefpga-flow $(FORGE_FLOW) && \
		git -C $(FORGE_FLOW) checkout bfe5725837a460ccac6f1f56a611b0e9231dc6f1 && \
		git -C $(FORGE_FLOW) submodule update --init --recursive; \
	else \
		echo "forgefpga-flow already present at $(FORGE_FLOW)"; \
	fi

sim-csd:
	@test -x "$(FORGE_FLOW)/sim.sh" || { echo "Run 'make setup-fpga' first"; exit 1; }
	./$(FORGE_FLOW)/sim.sh csd_inv_sqrt2_tb $(BUILD_DIR)/sim_csd fpga/rtl/quantum/csd_inv_sqrt2.v fpga/tb/csd_inv_sqrt2_tb.v

sim-modmul:
	@test -x "$(FORGE_FLOW)/sim.sh" || { echo "Run 'make setup-fpga' first"; exit 1; }
	./$(FORGE_FLOW)/sim.sh modmul_3329_tb $(BUILD_DIR)/sim_modmul fpga/rtl/mlkem/modmul_3329.v fpga/tb/modmul_3329_tb.v

sim-quantum:
	@test -x "$(FORGE_FLOW)/sim.sh" || { echo "Run 'make setup-fpga' first"; exit 1; }
	./$(FORGE_FLOW)/sim.sh sqc_quantum_tb $(BUILD_DIR)/sim_quantum $(QUANTUM_SRCS) fpga/tb/sqc_quantum_tb.v

bitstream-quantum:
	@test -x "$(FORGE_FLOW)/flow.sh" || { echo "Run 'make setup-fpga' first"; exit 1; }
	./$(FORGE_FLOW)/flow.sh sqc_quantum_top $(PCF) $(BUILD_DIR)/quantum $(QUANTUM_SRCS)
	@mkdir -p firmware/data/fpga && cp $(BUILD_DIR)/quantum/bitstream_spi.bin firmware/data/fpga/sqc_quantum.bin

bitstream-mlkem:
	@test -x "$(FORGE_FLOW)/flow.sh" || { echo "Run 'make setup-fpga' first"; exit 1; }
	./$(FORGE_FLOW)/flow.sh sqc_mlkem_top $(PCF) $(BUILD_DIR)/mlkem $(MLKEM_SRCS)
	@mkdir -p firmware/data/fpga && cp $(BUILD_DIR)/mlkem/bitstream_spi.bin firmware/data/fpga/sqc_mlkem.bin

bitstreams: bitstream-quantum bitstream-mlkem

fw-build:
	pio run -d firmware

clean:
	rm -rf $(BUILD_DIR) ref/build firmware/.pio
