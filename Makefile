# ViceDrive for PengVIn: builds the native mod library vicedrive.so.
CXX      ?= g++
CXXFLAGS ?= -O2
CXXFLAGS += -std=c++20 -fPIC -Wall -Wextra -Werror -Isrc -Ithird_party/pengvin
LDFLAGS  += -shared -pthread
LDLIBS   += -lpthread

SRC := src/mod.cpp src/overlay.cpp src/radio.cpp src/spotify.cpp src/programs.cpp \
       src/telemetry.cpp src/telemetry_native.cpp src/drive.cpp src/media.cpp
OBJ := $(SRC:.cpp=.o)

all: vicedrive.so

vicedrive.so: $(OBJ)
	$(CXX) $(LDFLAGS) -o $@ $(OBJ) $(LDLIBS)

src/%.o: src/%.cpp $(wildcard src/*.h) third_party/pengvin/pengvin_mod.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

# Host test: a stub pengvin host, a real ffmpeg behind programs.run, and the pure-logic checks.
TEST_OBJ := $(filter-out src/mod.o,$(OBJ)) src/mod.o
host_test: $(OBJ) tests/host_test.cpp
	$(CXX) -O1 -std=c++20 -Wall -Wextra -Isrc -Ithird_party/pengvin -pthread -o $@ tests/host_test.cpp $(OBJ) $(LDLIBS)

test: host_test
	./host_test

clean:
	rm -f $(OBJ) vicedrive.so host_test

.PHONY: all clean test
