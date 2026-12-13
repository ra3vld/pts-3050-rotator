# Offline by design. No serial port is opened by any make target.
ifneq ($(wildcard .tools/sdcc/usr/bin/sdcc),)
export PATH := $(CURDIR)/.tools/sdcc/usr/bin:$(PATH)
endif

CC ?= cc
SDCC ?= sdcc
ISP_PYTHON ?= $(if $(wildcard .tools/isp/bin/python),.tools/isp/bin/python,python3)
CORE := src/limits.c src/rs485.c src/heartbeat.c src/diagnostic.c
SOURCES := src/main.c src/board.c $(CORE)
HEADERS := $(wildcard src/*.h)
HOST_FLAGS := -std=c11 -O2 -Wall -Wextra -Werror -pedantic -Isrc
MCU_FLAGS := -mmcs51 --model-small --std-c11 --opt-code-size --no-xinit-opt --Werror
LINK_FLAGS := --iram-size 256 --xram-size 2048 --code-size 65024
SILENT := build/rx/pd3050-rx
BENCH := build/bench/pd3050-bench
MOTOR := build/motor-test/pd3050-motor-test
JOG := build/motor-jog/pd3050-motor-jog
MICRO := build/motor-microstep/pd3050-motor-microstep
PANEL_J6 := build/motor-panel-j6/pd3050-panel-j6
MOTOR_SOURCES := $(SOURCES) src/motor_test.c
JOG_SOURCES := $(SOURCES) src/motor_jog.c
MICRO_SOURCES := $(JOG_SOURCES) src/panel.c
MICRO_PROFILE := -DMOTOR_JOG=1 -DMOTOR_JOG_MICROSTEPS=16 -DMOTOR_PANEL=1
MICRO_FLAGS := $(MCU_FLAGS) --stack-auto
TESTS := build/test-rx build/test-bench build/test-even build/test-odd build/test-slow

.PHONY: all firmware bench motor-test motor-jog motor-microstep test check-isp check-bench check-motor check-jog check-microstep sim sim-motor sim-jog sim-microstep clean
.PHONY: panel-web panel-local motor-panel-j6 check-panel-j6 sim-panel-j6 test-panel-web
.PHONY: webinstaller test-webinstaller
.DELETE_ON_ERROR:
all: test firmware
firmware: $(SILENT).sha256
bench: $(BENCH).sha256
motor-test: $(MOTOR).sha256
motor-jog: $(JOG).sha256
motor-microstep: $(MICRO).sha256
motor-panel-j6: $(PANEL_J6).sha256
panel-web:
	python3 -m http.server --bind 127.0.0.1 8305 --directory web
panel-local: build/panel-local/index.html
build/panel-local/index.html: web/index.html web/style.css web/serial.js web/isp.js web/flash.js web/rotator.js web/app.js web/icon-192.png tools/build_panel_local.py
	python3 tools/build_panel_local.py $@
test-panel-web: $(PANEL_J6).hex $(PANEL_J6).bin
	node tests/test_web_isp.cjs $(PANEL_J6).hex $(PANEL_J6).bin
webinstaller:
	python3 -B tools/build_webinstaller.py
test-webinstaller: webinstaller
	@set -e; for image in build/webinstaller/firmware/*.hex; do node tests/test_web_isp.cjs "$$image"; done

build/rx/%.rel: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SDCC) $(MCU_FLAGS) -DBENCH_QUERY=0 -c $< -o $@
build/bench/%.rel: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SDCC) $(MCU_FLAGS) -DBENCH_QUERY=1 -c $< -o $@
build/motor-test/%.rel: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SDCC) $(MCU_FLAGS) -DMOTOR_TEST=1 -c $< -o $@
build/motor-jog/%.rel: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SDCC) $(MCU_FLAGS) -DMOTOR_JOG=1 -c $< -o $@
build/motor-microstep/%.rel: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SDCC) $(MICRO_FLAGS) $(MICRO_PROFILE) -c $< -o $@
build/motor-panel-j6/%.rel: src/%.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(SDCC) $(MICRO_FLAGS) $(MICRO_PROFILE) -DPANEL_J6_ISOLATED=1 -c $< -o $@

$(SILENT).ihx: $(SOURCES:src/%.c=build/rx/%.rel)
	$(SDCC) $(MCU_FLAGS) $(LINK_FLAGS) $^ -o $@
$(BENCH).ihx: $(SOURCES:src/%.c=build/bench/%.rel)
	$(SDCC) $(MCU_FLAGS) $(LINK_FLAGS) $^ -o $@
$(MOTOR).ihx: $(MOTOR_SOURCES:src/%.c=build/motor-test/%.rel)
	$(SDCC) $(MCU_FLAGS) $(LINK_FLAGS) $^ -o $@
$(JOG).ihx: $(JOG_SOURCES:src/%.c=build/motor-jog/%.rel)
	$(SDCC) $(MCU_FLAGS) $(LINK_FLAGS) $^ -o $@
$(MICRO).ihx: $(MICRO_SOURCES:src/%.c=build/motor-microstep/%.rel)
	$(SDCC) $(MICRO_FLAGS) $(LINK_FLAGS) $^ -o $@
$(PANEL_J6).ihx: $(MICRO_SOURCES:src/%.c=build/motor-panel-j6/%.rel)
	$(SDCC) $(MICRO_FLAGS) $(LINK_FLAGS) $^ -o $@
$(SILENT).hex $(BENCH).hex $(MOTOR).hex $(JOG).hex $(MICRO).hex $(PANEL_J6).hex: %.hex: %.ihx
	packihx $< > $@
$(SILENT).bin $(BENCH).bin $(MOTOR).bin $(JOG).bin $(MICRO).bin $(PANEL_J6).bin: %.bin: %.ihx
	makebin -p -s 65536 $< $@
$(SILENT).sha256 $(BENCH).sha256 $(MOTOR).sha256 $(JOG).sha256 $(MICRO).sha256 $(PANEL_J6).sha256: %.sha256: %.hex %.bin
	sha256sum $^ > $@
	sha256sum -c $@

build/test-rx: PROFILE := -DBENCH_QUERY=0
build/test-bench: PROFILE := -DBENCH_QUERY=1
build/test-even: PROFILE := -DBENCH_QUERY=1 -DUART_FRAME=FRAME_8E1
build/test-odd: PROFILE := -DBENCH_QUERY=1 -DUART_FRAME=FRAME_8O1
build/test-slow: PROFILE := -DBENCH_QUERY=1 -DUART_FRAME=FRAME_8E1 -DUART_BAUD=1200UL -DACTIVE_LOW_MASK=9 -DSWAP_ENDS_MASK=3
$(TESTS): tests/test.c $(CORE) $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(PROFILE) $(CORE) tests/test.c -o $@
build/test-motor: tests/test_motor.c src/motor_test.c src/limits.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) -DMOTOR_TEST=1 src/motor_test.c src/limits.c tests/test_motor.c -o $@
build/test-jog: JOG_PROFILE := -DMOTOR_JOG=1
build/test-jog-odd: JOG_PROFILE := -DMOTOR_JOG=1 -DMOTOR_JOG_STEPS=7 -DACTIVE_LOW_MASK=9 -DSWAP_ENDS_MASK=1 -DMOTOR_JOG_REVERSE_AXES=0
build/test-jog build/test-jog-odd: tests/test_jog.c src/motor_jog.c src/limits.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(JOG_PROFILE) src/motor_jog.c src/limits.c tests/test_jog.c -o $@
build/test-microstep: tests/test_microstep.c src/motor_jog.c src/limits.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(MICRO_PROFILE) src/motor_jog.c src/limits.c tests/test_microstep.c -lm -o $@
build/test-panel: tests/test_panel.c src/panel.c src/motor_jog.c src/limits.c $(HEADERS) Makefile
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(MICRO_PROFILE) src/panel.c src/motor_jog.c src/limits.c tests/test_panel.c -o $@
test: $(TESTS) build/test-motor build/test-jog build/test-jog-odd build/test-microstep build/test-panel
	@set -e; for executable in $(TESTS); do ./$$executable; done
	./build/test-motor
	./build/test-jog
	./build/test-jog-odd
	./build/test-microstep
	./build/test-panel
	python3 -B -m unittest discover -s tests -p "test_*.py"

check-isp: firmware
	sha256sum -c $(SILENT).sha256
	$(ISP_PYTHON) tools/check_image.py $(SILENT)
check-bench: bench
	sha256sum -c $(BENCH).sha256
	$(ISP_PYTHON) tools/check_image.py $(BENCH)
check-motor: motor-test
	sha256sum -c $(MOTOR).sha256
	$(ISP_PYTHON) tools/check_image.py $(MOTOR)
check-jog: motor-jog
	sha256sum -c $(JOG).sha256
	$(ISP_PYTHON) tools/check_image.py $(JOG)
check-microstep: motor-microstep
	sha256sum -c $(MICRO).sha256
	$(ISP_PYTHON) tools/check_image.py $(MICRO)
check-panel-j6: motor-panel-j6
	sha256sum -c $(PANEL_J6).sha256
	$(ISP_PYTHON) tools/check_image.py $(PANEL_J6)
sim: firmware
	python3 tests/sim.py $(SILENT)
sim-motor: motor-test
	python3 tests/sim.py $(MOTOR) --motor
sim-jog: motor-jog
	python3 tests/sim.py $(JOG) --jog
sim-microstep: motor-microstep
	python3 tests/sim.py $(MICRO) --microstep
sim-panel-j6: motor-panel-j6
	python3 tests/sim.py $(PANEL_J6) --microstep --isolated-j6

clean:
	rm -rf build

include control/build.mk

.PHONY: test-controller-installer
test-controller-installer: build/test-controller-isp
	./build/test-controller-isp
	node tests/test_controller_isp.cjs firmware/pd3050-panel-j6.hex

build/test-controller-isp: tests/test_controller_isp.cpp integrations/controller-isp/pd3050_isp_bridge.hpp $(wildcard tests/isp_uart_stub/*.h tests/isp_uart_stub/driver/*.h)
	@mkdir -p $(@D)
	$(CXX) -std=c++17 -O2 -Wall -Wextra -Werror -pedantic -Iintegrations/controller-isp -Itests/isp_uart_stub $< -o $@
