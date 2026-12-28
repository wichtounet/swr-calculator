default: release_debug

.PHONY: default release debug all clean test

include make-utils/flags.mk
include make-utils/cpp-utils.mk

# Use C++26
$(eval $(call use_cpp26))

CXX_FLAGS += -pthread -isystem cpp-httplib

# Override the default -march=native, for binaries that run on another machine
ifneq (,$(MARCH))
CXX_FLAGS += -march=$(MARCH)
endif

$(eval $(call auto_folder_compile,src))
$(eval $(call auto_add_executable,swr_calculator))

# The tests use everything except the main function
TEST_FILES := $(wildcard test/*.cpp)
$(eval $(call test_folder_compile,,-isystem doctest/doctest))
$(eval $(call add_executable,swr_calculator_test,$(filter-out src/main.cpp,$(wildcard src/*.cpp)) $(TEST_FILES)))
AUTO_CXX_SRC_FILES += $(TEST_FILES)

release_debug: release_debug_swr_calculator
release: release_swr_calculator
debug: debug_swr_calculator

all: release release_debug debug

# Must run from the root of the repository, for stock-data
test: $(release_debug)/bin/swr_calculator_test
	./$<

clean:
	rm -rf release/
	rm -rf release_debug/
	rm -rf debug/

include make-utils/cpp-utils-finalize.mk
