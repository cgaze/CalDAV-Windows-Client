# Cross-build Cliente CalDAV (MinGW-w64) from Linux or MSYS2
CXX      := x86_64-w64-mingw32-g++
WINDRES  := x86_64-w64-mingw32-windres
CXXFLAGS ?= -O2 -std=c++17 -municode -DUNICODE -D_UNICODE -DWIN32_LEAN_AND_MEAN -DNOMINMAX -finput-charset=UTF-8 -fexec-charset=UTF-8 -Isrc -Wall
LDFLAGS  := -mwindows -municode -static -static-libgcc -static-libstdc++
LIBS     := -lwinhttp -lcomctl32 -lshell32 -lgdi32 -luser32 -lole32 -luuid -ladvapi32

BUILD    := build-mingw
OUT      := $(BUILD)/ClienteCalDAV.exe

SRCS := src/main.cpp src/ical.cpp src/caldav.cpp src/demo.cpp src/credentials.cpp src/notifications.cpp
OBJS := $(SRCS:src/%.cpp=$(BUILD)/%.o)
RES  := $(BUILD)/app.res

.PHONY: all clean

all: $(OUT)

$(BUILD):
	mkdir -p $(BUILD)

$(BUILD)/%.o: src/%.cpp | $(BUILD)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(RES): src/app.rc src/resource.h src/app.ico src/app.manifest | $(BUILD)
	$(WINDRES) -Isrc $< -O coff -o $@

$(OUT): $(OBJS) $(RES)
	$(CXX) $(LDFLAGS) -o $@ $(OBJS) $(RES) $(LIBS)
	@echo "Built $@"

clean:
	rm -rf $(BUILD)
