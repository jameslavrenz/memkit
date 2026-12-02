# Host benchmark driver. Invoke from the repo root:
#   make -f benchmarks/etl/Makefile quick
#   make -f benchmarks/etl/Makefile host
#
# MCU ports are described in ports/README.md and are not built or flashed here.

HERE := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
ROOT := $(abspath $(HERE)/../..)

CXX ?= c++
OPT ?= O2
LTO ?= 0
QUICK ?= 0

ifeq ($(OPT),O2)
  OPTFLAG := -O2
else ifeq ($(OPT),O3)
  OPTFLAG := -O3
else ifeq ($(OPT),Os)
  OPTFLAG := -Os
else
  $(error OPT must be O2, O3, or Os)
endif

LTOFLAG :=
ifeq ($(LTO),1)
  LTOFLAG := -flto
endif

QUICKFLAG :=
ifeq ($(QUICK),1)
  QUICKFLAG := -DMEMKIT_BENCH_QUICK=1
endif

ETL_INC := $(ROOT)/third_party/etl-20.49.0/include
BUILD := $(HERE)/out/build-$(OPT)-lto$(LTO)$(if $(filter 1,$(QUICK)),-quick,)
TAG := $(OPT)$(if $(filter 1,$(LTO)),-lto,)

CXXFLAGS := -std=c++26 $(OPTFLAG) $(LTOFLAG) -fno-exceptions -fno-rtti \
	-Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT)/include -I$(HERE) -I$(ETL_INC) \
	-DMEMKIT_MCU=1 \
	-DMEMKIT_BENCH_OPT=\"$(OPT)\" \
	-DMEMKIT_BENCH_LTO=$(LTO) \
	-DMEMKIT_BENCH_COMPILER=\"apple-clang\" \
	$(QUICKFLAG)

SRCS := bench_main.cpp bench_runtime.cpp bench_vector.cpp bench_queue.cpp \
	bench_ring.cpp bench_hashmap.cpp bench_stack.cpp
OBJS := $(addprefix $(BUILD)/,$(SRCS:.cpp=.o))
MEMKIT_HDRS := $(shell find $(ROOT)/include/memkit -name '*.hpp' -o -name '*.h')
BENCH_HDRS := $(wildcard $(HERE)/*.hpp $(HERE)/*.h)

.PHONY: quick host run bench asan size asm clean

quick:
	$(MAKE) -f $(HERE)/Makefile OPT=O2 LTO=0 QUICK=1 run REPS=3 OUT=$(HERE)/out/quick.csv

host:
	$(MAKE) -f $(HERE)/Makefile OPT=O2 LTO=0 run REPS=30 OUT=$(HERE)/out/O2.csv
	$(MAKE) -f $(HERE)/Makefile OPT=O3 LTO=0 run REPS=30 OUT=$(HERE)/out/O3.csv
	$(MAKE) -f $(HERE)/Makefile OPT=Os LTO=0 run REPS=30 OUT=$(HERE)/out/Os.csv
	$(MAKE) -f $(HERE)/Makefile OPT=O2 LTO=1 run REPS=30 OUT=$(HERE)/out/O2-lto.csv
	$(MAKE) -f $(HERE)/Makefile asan
	$(MAKE) -f $(HERE)/Makefile size
	$(MAKE) -f $(HERE)/Makefile asm
	$(MAKE) -f $(HERE)/Makefile aggregate

REPS ?= 30
OUT ?= $(HERE)/out/$(TAG).csv

run: $(BUILD)/bench
	mkdir -p $(HERE)/out
	($(BUILD)/bench --reps $(REPS) --out $(OUT); echo $$? > $(HERE)/out/$(TAG).exit) 2>&1 | tee $(HERE)/out/$(TAG).log

bench: $(BUILD)/bench

$(BUILD)/bench: $(OBJS)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJS)

$(BUILD)/%.o: $(HERE)/%.cpp $(MEMKIT_HDRS) $(BENCH_HDRS) | $(BUILD)
	$(CXX) $(CXXFLAGS) -c -o $@ $<

$(BUILD):
	mkdir -p $(BUILD)

ASAN_DIR := $(HERE)/out/build-asan
ASAN_CXX := -std=c++26 -O1 -g -fno-exceptions -fno-rtti -fsanitize=address,undefined \
	-Wall -Wextra -Wno-unused-parameter \
	-I$(ROOT)/include -I$(HERE) -I$(ETL_INC) \
	-DMEMKIT_MCU=1 -DMEMKIT_BENCH_OPT=\"O1\" -DMEMKIT_BENCH_LTO=0 \
	-DMEMKIT_BENCH_COMPILER=\"apple-clang\" -DMEMKIT_BENCH_SANITIZE=1

ASAN_OBJS := $(addprefix $(ASAN_DIR)/,$(SRCS:.cpp=.o))

asan: $(ASAN_DIR)/bench
	(ASAN_OPTIONS=halt_on_error=0:exitcode=1 UBSAN_OPTIONS=halt_on_error=0:print_stacktrace=1 \
		$(ASAN_DIR)/bench --check --out $(HERE)/out/asan.csv; echo $$? > $(HERE)/out/asan.exit) 2>&1 | tee $(HERE)/out/asan.log

$(ASAN_DIR)/bench: $(ASAN_OBJS)
	$(CXX) $(ASAN_CXX) -o $@ $(ASAN_OBJS)

$(ASAN_DIR)/%.o: $(HERE)/%.cpp $(MEMKIT_HDRS) $(BENCH_HDRS) | $(ASAN_DIR)
	$(CXX) $(ASAN_CXX) -c -o $@ $<

$(ASAN_DIR):
	mkdir -p $(ASAN_DIR)

SIZE_CXX := -std=c++26 -Os -ffunction-sections -fdata-sections -fno-exceptions -fno-rtti \
	-I$(ROOT)/include -I$(HERE) -I$(ETL_INC) -DMEMKIT_MCU=1
SIZE_LD := -Wl,-dead_strip

size:
	mkdir -p $(HERE)/out/size
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_EMPTY -o $(HERE)/out/size/empty $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_VECTOR_MK -Wl,-map,$(HERE)/out/size/vector_mk.map -o $(HERE)/out/size/vector_mk $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_VECTOR_ETL -Wl,-map,$(HERE)/out/size/vector_etl.map -o $(HERE)/out/size/vector_etl $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_QUEUE_MK -Wl,-map,$(HERE)/out/size/queue_mk.map -o $(HERE)/out/size/queue_mk $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_QUEUE_ETL -Wl,-map,$(HERE)/out/size/queue_etl.map -o $(HERE)/out/size/queue_etl $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_RING_MK -Wl,-map,$(HERE)/out/size/ring_mk.map -o $(HERE)/out/size/ring_mk $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_RING_ETL -Wl,-map,$(HERE)/out/size/ring_etl.map -o $(HERE)/out/size/ring_etl $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_HASH_MK -Wl,-map,$(HERE)/out/size/hash_mk.map -o $(HERE)/out/size/hash_mk $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_HASH_ETL -Wl,-map,$(HERE)/out/size/hash_etl.map -o $(HERE)/out/size/hash_etl $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_STACK_MK -Wl,-map,$(HERE)/out/size/stack_mk.map -o $(HERE)/out/size/stack_mk $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	$(CXX) $(SIZE_CXX) $(SIZE_LD) -DSIZE_STACK_ETL -Wl,-map,$(HERE)/out/size/stack_etl.map -o $(HERE)/out/size/stack_etl $(HERE)/size_case.cpp $(HERE)/bench_runtime.cpp
	size -m $(HERE)/out/size/empty $(HERE)/out/size/vector_mk $(HERE)/out/size/vector_etl \
		$(HERE)/out/size/queue_mk $(HERE)/out/size/queue_etl $(HERE)/out/size/ring_mk $(HERE)/out/size/ring_etl \
		$(HERE)/out/size/hash_mk $(HERE)/out/size/hash_etl $(HERE)/out/size/stack_mk $(HERE)/out/size/stack_etl \
		> $(HERE)/out/size/sizes.txt
	cat $(HERE)/out/size/sizes.txt

asm:
	mkdir -p $(HERE)/out/asm
	$(CXX) -std=c++26 -O2 -fno-exceptions -fno-rtti -I$(ROOT)/include -I$(HERE) -I$(ETL_INC) -DMEMKIT_MCU=1 \
		-S -o $(HERE)/out/asm/probe.s $(HERE)/asm_probe.cpp

aggregate:
	python3 $(HERE)/aggregate.py

clean:
	rm -rf $(HERE)/out
