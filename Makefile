# Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
#
# demacOprx release
# Source Code License Grant: The authors hereby grant to Licensee
# personal permission to use and modify the Licensed Source Code
# for the sole purpose of studying while attending the course CO2018.
#
INC = -Iinclude
LIB = -lpthread

SRC = src
OBJ = obj
INCLUDE = include

CC = gcc
CXX = g++
DEBUG = -g
CFLAGS = -Wall -c $(DEBUG)
LFLAGS = -Wall $(DEBUG)

vpath %.c $(SRC)
vpath %.cpp $(SRC)
vpath %.h $(INCLUDE)

CFLAGS =   -std=gnu11 -c $(DEBUG)
CXXFLAGS = -std=gnu++14 -c $(DEBUG)

# Verilator configuration
VERILATOR_ROOT ?= /usr/share/verilator
ifeq ($(shell uname -s),Darwin)
    ifeq ($(shell uname -m),arm64)
        CFLAGS = -Wall -c $(DEBUG)
        CXXFLAGS = -Wall -std=c++14 -c $(DEBUG)
	ifneq ($(wildcard /usr/local/share/verilator/include/verilated.h),)
            VERILATOR_ROOT := /usr/local/share/verilator
	else
            VERILATOR_ROOT := /opt/homebrew/share/verilator
        endif
    else
        VERILATOR_ROOT ?= /usr/local/share/verilator
    endif
endif
export VERILATOR_ROOT

MAKE = $(CC) $(INC)
CXX_MAKE = $(CXX) -iquote include -I$(VERILATOR_ROOT)/include -I$(VERILATOR_ROOT)/include/vltstd

# Object files needed by modules
MEM_OBJ = $(addprefix $(OBJ)/, paging.o mem.o cpu.o loader.o)
SYSCALL_OBJ = $(addprefix $(OBJ)/, syscall.o sys_pid.o sys_mem.o sys_listsyscall.o)
OS_OBJ = $(addprefix $(OBJ)/, cpu.o mem.o loader.o queue.o os.o sched.o timer.o mm-vm.o mm64.o mm.o mm-memphy.o libstd.o libmem.o)
OS_OBJ += $(SYSCALL_OBJ)

# VDMA objects (from Verilator)
VDMA_CLASSES_FAST = Vdma_top Vdma_top___024root__DepSet_had36784a__0 Vdma_top___024root__DepSet_hbdce0907__0
VDMA_CLASSES_SLOW = Vdma_top___024root__Slow Vdma_top___024root__DepSet_had36784a__0__Slow Vdma_top___024root__DepSet_hbdce0907__0__Slow Vdma_top___024unit__Slow Vdma_top___024unit__DepSet_hf68f5ab9__0__Slow
VDMA_SUPPORT_FAST = Vdma_top__Dpi Vdma_top__Trace__0
VDMA_SUPPORT_SLOW = Vdma_top__Syms Vdma_top__Trace__0__Slow Vdma_top__TraceDecls__0__Slow
VDMA_GLOBAL_FAST = verilated verilated_dpi verilated_vcd_c verilated_threads

VDMA_OBJ_FAST = $(addprefix $(OBJ)/, $(addsuffix .o, $(VDMA_CLASSES_FAST) $(VDMA_SUPPORT_FAST) $(VDMA_GLOBAL_FAST)))
VDMA_OBJ_SLOW = $(addprefix $(OBJ)/, $(addsuffix .o, $(VDMA_CLASSES_SLOW) $(VDMA_SUPPORT_SLOW)))

# User C++ classes
VDMA_USER_CLASSES = dpi_rtl sysbus dma_c_testbench
VDMA_USER_OBJ = $(addprefix $(OBJ)/, $(addsuffix .o, $(VDMA_USER_CLASSES)))

# For OS target: dma_c_testbench compiled with DMA_MAIN=0 (default)
VDMA_USER_OBJ_OS = $(OBJ)/dpi_rtl.o $(OBJ)/sysbus.o $(OBJ)/dma_c_testbench.o
# For DMA target: dma_c_testbench compiled with DMA_MAIN=1
VDMA_USER_OBJ_DMA = $(OBJ)/dpi_rtl.o $(OBJ)/sysbus.o $(OBJ)/dma_c_testbench_dma.o

VDMA_OBJ_OS = $(VDMA_OBJ_FAST) $(VDMA_OBJ_SLOW) $(VDMA_USER_OBJ_OS)
VDMA_OBJ_DMA = $(VDMA_OBJ_FAST) $(VDMA_OBJ_SLOW) $(VDMA_USER_OBJ_DMA)

OS_OBJ += $(VDMA_OBJ_OS)

SCHED_OBJ = $(addprefix $(OBJ)/, cpu.o loader.o)
HEADER = $(wildcard $(INCLUDE)/*.h)
  
all: os
#mem sched os

.PHONY: test-region
test-region: $(OBJ) $(SRC)/syscalltbl.lst
	$(CC) $(INC) -std=gnu11 -g -ffunction-sections -fdata-sections \
		src/libmem.c src/mm-vm.c src/syscall.c src/sys_mem.c src/sys_pid.c \
		src/sys_listsyscall.c tests/test_vm_region_list.c \
		-Wl,--gc-sections $(LIB) \
		-o $(OBJ)/test_vm_region_list
	./$(OBJ)/test_vm_region_list

# Just compile memory management modules
mem: $(MEM_OBJ)
	$(MAKE) $(LFLAGS) $(MEM_OBJ) -o mem $(LIB)

# Just compile scheduler
sched: $(SCHED_OBJ)
	$(MAKE) $(LFLAGS) $(MEM_OBJ) -o sched $(LIB)

# Compile DMA testbench with C 
# define DMA_MAIN=1 in src/dma_c_testbench.cpp to enable main()
dma: $(OBJ) $(VDMA_OBJ_FAST) $(VDMA_OBJ_SLOW) $(OBJ)/dpi_rtl.o $(OBJ)/sysbus.o $(OBJ)/dma_c_testbench_dma.o
	$(CXX) $(LFLAGS) $(VDMA_OBJ_FAST) $(VDMA_OBJ_SLOW) $(OBJ)/dpi_rtl.o $(OBJ)/sysbus.o $(OBJ)/dma_c_testbench_dma.o -o dma_testbench $(LIB)

# Compile dma_c_testbench with DMA_MAIN=1 for standalone testbench
$(OBJ)/dma_c_testbench_dma.o: src/dma_c_testbench.cpp ${HEADER} $(OBJ)
	$(CXX_MAKE) $(CXXFLAGS) -DDEBUG_ENABLED=1 -DDMA_MAIN=1 $< -o $@

# Compile syscall
$(SRC)/syscalltbl.lst: $(SRC)/syscall.tbl
	@awk '$$1 ~ /^[0-9]+$$/ && NF >= 3 { print $$1, $$3 }' $< | \
		sort -n | \
		awk '{ printf "__SYSCALL(%s, %s)\n", $$1, $$2 }' > $@

# Compile the whole OS simulation
os: $(OBJ) $(SRC)/syscalltbl.lst $(OS_OBJ)
	$(CXX) $(LFLAGS) $(OS_OBJ) -o os $(LIB) -lpthread

$(OBJ)/%.o: %.c ${HEADER} $(OBJ)
	$(MAKE) $(CFLAGS) $< -o $@

$(OBJ)/%.o: %.cpp ${HEADER} $(OBJ)
	$(CXX_MAKE) $(CXXFLAGS) -DDEBUG_ENABLED=1 $< -o $@

# Compile dma_c_testbench for OS target with DMA_MAIN=0 (library mode)
$(OBJ)/dma_c_testbench.o: src/dma_c_testbench.cpp ${HEADER} $(OBJ)
	$(CXX_MAKE) $(CXXFLAGS) -DDEBUG_ENABLED=1 -DDMA_MAIN=0 $< -o $@

# Verilated
$(OBJ)/verilated.o: $(VERILATOR_ROOT)/include/verilated.cpp
	$(CXX_MAKE) $(CXXFLAGS) -DDEBUG_ENABLED=1 -I$(VERILATOR_ROOT)/include $< -o $@

# Verilated global objects (from verilated.mk)
$(OBJ)/verilated_%.o: $(VERILATOR_ROOT)/include/verilated_%.cpp
	$(CXX_MAKE) $(CXXFLAGS) -DDEBUG_ENABLED=1 -I$(VERILATOR_ROOT)/include $< -o $@

# Prepare objectives container
$(OBJ):
	mkdir -p $(OBJ)

clean:
	rm -f $(SRC)/*.lst
	rm -f $(OBJ)/*.o $(OBJ)/test_vm_region_list $(OBJ)/test_vm_region_list.exe os sched mem pdg dma_testbench *.vcd
	rm -rf $(OBJ)

.PHONY: test-mm64
test-mm64: $(OBJ)
	$(CC) $(INC) -std=gnu11 -g -DMM64 -ffunction-sections -fdata-sections \
		src/mm64.c src/mm-vm.c src/mm-memphy.c src/libmem.c tests/test_mm64.c \
		-Wl,--gc-sections $(LIB) \
		-o $(OBJ)/test_mm64
	./$(OBJ)/test_mm64

.PHONY: example-paging64
example-paging64: $(OBJ)
	$(CC) $(INC) -std=gnu11 -g -DMM64 -ffunction-sections -fdata-sections \
		src/mm64.c src/mm-vm.c src/mm-memphy.c src/libmem.c src/sysbus.c \
		tests/dma_stub.c tests/example_paging64.c \
		-Wl,--gc-sections $(LIB) \
		-o $(OBJ)/example_paging64
	./$(OBJ)/example_paging64

# System Calls + synchronization regression suite (Phuoc).
# These unit tests use mocks for selected memory handlers. They do not
# replace the real OS DMA integration tests or the team's MM64 tests.
SYSCALL_TEST_CFLAGS = $(INC) -std=gnu11 -g -Wall -Wextra -ffunction-sections -fdata-sections
SYSCALL_TEST_LFLAGS = -Wl,--gc-sections $(LIB)

$(OBJ)/test_syscall_header_guard_phuoc: tests/test_syscall_header_guard_phuoc.c $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) $< $(SYSCALL_TEST_LFLAGS) -o $@

$(OBJ)/test_syscall_dispatch_phuoc: src/syscall.c tests/test_syscall_dispatch_phuoc.c $(SRC)/syscalltbl.lst $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) src/syscall.c tests/test_syscall_dispatch_phuoc.c $(SYSCALL_TEST_LFLAGS) -o $@

$(OBJ)/test_syscall_pid_phuoc: src/sys_pid.c tests/test_syscall_pid_phuoc.c $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) src/sys_pid.c tests/test_syscall_pid_phuoc.c $(SYSCALL_TEST_LFLAGS) -o $@

$(OBJ)/test_syscall_pid_concurrent_phuoc: src/sys_pid.c tests/test_syscall_pid_concurrent_phuoc.c $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) src/sys_pid.c tests/test_syscall_pid_concurrent_phuoc.c $(SYSCALL_TEST_LFLAGS) -o $@

$(OBJ)/test_syscall_mem_ownership_phuoc: src/sys_mem.c src/sys_pid.c src/mm-memphy.c tests/test_syscall_mem_ownership_phuoc.c $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) src/sys_mem.c src/sys_pid.c src/mm-memphy.c tests/test_syscall_mem_ownership_phuoc.c $(SYSCALL_TEST_LFLAGS) -o $@

$(OBJ)/test_syscall_map_swp_phuoc: src/sys_mem.c src/sys_pid.c src/mm-memphy.c tests/test_syscall_map_swp_phuoc.c $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) src/sys_mem.c src/sys_pid.c src/mm-memphy.c tests/test_syscall_map_swp_phuoc.c $(SYSCALL_TEST_LFLAGS) -o $@

$(OBJ)/test_sched_lifecycle_phuoc: src/sched.c src/queue.c tests/test_sched_lifecycle_phuoc.c $(HEADER) | $(OBJ)
	$(CC) $(SYSCALL_TEST_CFLAGS) src/sched.c src/queue.c tests/test_sched_lifecycle_phuoc.c $(SYSCALL_TEST_LFLAGS) -o $@

.PHONY: test-syscall test-syscall-style

test-syscall: $(OBJ)/test_syscall_header_guard_phuoc \
              $(OBJ)/test_syscall_dispatch_phuoc \
              $(OBJ)/test_syscall_pid_phuoc \
              $(OBJ)/test_syscall_pid_concurrent_phuoc \
              $(OBJ)/test_syscall_mem_ownership_phuoc \
              $(OBJ)/test_syscall_map_swp_phuoc \
              $(OBJ)/test_sched_lifecycle_phuoc
	@set -e; for test in \
	  test_syscall_header_guard_phuoc \
	  test_syscall_dispatch_phuoc \
	  test_syscall_pid_phuoc \
	  test_syscall_pid_concurrent_phuoc \
	  test_syscall_mem_ownership_phuoc \
	  test_syscall_map_swp_phuoc \
	  test_sched_lifecycle_phuoc; do \
	  echo "===== $$test ====="; ./$(OBJ)/$$test; \
	done

test-syscall-style:
	@command -v clang-format >/dev/null || { echo "clang-format missing"; exit 1; }
	@set -e; for file in src/syscall.c src/sys_pid.c src/sys_mem.c src/sys_listsyscall.c src/libstd.c include/syscall.h; do \
	  clang-format --style=GNU "$$file" | cmp -s "$$file" - || { echo "GNU style FAIL: $$file"; exit 1; }; \
	  echo "GNU style PASS: $$file"; \
	done

.PHONY: test-memmap-real
test-memmap-real: $(OBJ)
	$(CC) $(INC) -std=gnu11 -g -DMM64 -ffunction-sections -fdata-sections \
		src/syscall.c src/sys_pid.c src/sys_mem.c \
		src/sys_listsyscall.c src/libstd.c src/libmem.c \
		src/mm64.c src/mm-vm.c src/mm-memphy.c \
		tests/test_memmap_real.c \
		-Wl,--gc-sections $(LIB) -o $(OBJ)/test_memmap_real
	./$(OBJ)/test_memmap_real
