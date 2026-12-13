CONTROL_J6 ?= 0
CONTROL_PFAIL_J12 ?= 0
CONTROL_NAME := control$(if $(filter 1,$(CONTROL_J6)),-j6)$(if $(filter 1,$(CONTROL_PFAIL_J12)),-pfail)
CONTROL_DIR := build/$(CONTROL_NAME)
CONTROL := $(CONTROL_DIR)/pd3050-$(CONTROL_NAME)
CONTROL_SRC := control/drive.c control/profile.c control/position.c control/wire.c control/hud.c src/limits.c
CONTROL_FLAGS := -DPD_CONTROL=1 -DACTIVE_LOW_MASK=0 -DSWAP_ENDS_MASK=0 -DMOTOR_JOG_REVERSE_AXES=1 -DMOTOR_JOG=1 -DMOTOR_JOG_MICROSTEPS=1 -DMOTOR_JOG_DUTY_PERCENT=30 -Icontrol -Isrc
CONTROL_SDCC ?= $(if $(and $(filter sdcc,$(SDCC)),$(wildcard /usr/bin/sdcc)),/usr/bin/sdcc,$(SDCC))
CONTROL_CC := -mmcs51 --std-c11 --model-large --stack-auto --opt-code-size --Werror -DCONTROL_J6=$(CONTROL_J6) -DCONTROL_PFAIL_J12=$(CONTROL_PFAIL_J12) $(CONTROL_FLAGS)
CONTROL_OBJECTS := $(addprefix $(CONTROL_DIR)/,$(notdir $(CONTROL_SRC:.c=.rel))) $(CONTROL_DIR)/hal.rel $(CONTROL_DIR)/u6.rel $(CONTROL_DIR)/board.rel
.PHONY: control pd3050-control test-control sim-control control-j6 sim-control-j6
.PHONY: control-pfail control-j6-pfail sim-control-pfail sim-control-j6-pfail
control-pfail:
	$(MAKE) CONTROL_PFAIL_J12=1 control
control-j6-pfail:
	$(MAKE) CONTROL_PFAIL_J12=1 CONTROL_J6=1 control
sim-control-pfail:
	$(MAKE) CONTROL_PFAIL_J12=1 sim-control
sim-control-j6-pfail:
	$(MAKE) CONTROL_PFAIL_J12=1 CONTROL_J6=1 sim-control
control-j6:
	$(MAKE) CONTROL_J6=1 control
sim-control-j6:
	$(MAKE) CONTROL_J6=1 sim-control
pd3050-control: control
control: $(CONTROL).sha256
$(CONTROL_DIR)/%.rel: control/%.c control/*.h $(HEADERS) control/build.mk
	@mkdir -p $(@D)
	$(CONTROL_SDCC) $(CONTROL_CC) -c $< -o $@
$(CONTROL_DIR)/%.rel: src/%.c $(HEADERS) control/build.mk
	@mkdir -p $(@D)
	$(CONTROL_SDCC) $(CONTROL_CC) -c $< -o $@
$(CONTROL).sha256: $(CONTROL_OBJECTS)
	$(CONTROL_SDCC) $(CONTROL_CC) $(LINK_FLAGS) $^ -o $(CONTROL).ihx
	packihx $(CONTROL).ihx > $(CONTROL).hex
	objcopy -I ihex -O binary $(CONTROL).ihx $(CONTROL).bin
	sha256sum $(CONTROL).hex $(CONTROL).bin > $@
	sha256sum -c $@
	$(ISP_PYTHON) tools/check_image.py $(CONTROL)
build/test-control: tests/control.c $(CONTROL_SRC) control/*.h $(HEADERS) control/build.mk
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(CONTROL_FLAGS) $(CONTROL_SRC) tests/control.c -o $@
build/test-control-position: tests/control_position.c $(CONTROL_SRC) control/*.h $(HEADERS) control/build.mk
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(CONTROL_FLAGS) $(CONTROL_SRC) $< -o $@
test-control: build/test-control build/test-control-position
	./build/test-control
	./build/test-control-position
sim-control: control
	python3 tests/control_sim.py $(CONTROL)

USC ?= ../../../hamradio/universal-shack-controller
BUS_OBJECTS := $(addprefix build/control/,$(notdir $(CONTROL_SRC:.c=.o)))
.PHONY: test-bus
build/control/%.o: control/%.c control/*.h $(HEADERS) control/build.mk
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(CONTROL_FLAGS) -c $< -o $@
build/control/limits.o: src/limits.c $(HEADERS) control/build.mk
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) $(CONTROL_FLAGS) -c $< -o $@
test-bus: $(BUS_OBJECTS)
	$(CXX) -std=c++20 -I$(USC)/components/rotator_core/upstream -I$(USC)/vendor/shack-libs/rotator_core/src \
		-iquote control -iquote src tests/control_bus.cpp $^ $(USC)/build-host/components/rotator_core/librotator_core.a -o build/test-bus
	./build/test-bus

G5500 ?= ../../g5500-controller/G5500_Fork
.PHONY: test-bus-g5500
test-bus-g5500: $(BUS_OBJECTS)
	$(CXX) -std=c++17 -I$(G5500) -I$(G5500)/src/shack-libs/rotator_core/src \
		-iquote control -iquote src tests/control_bus.cpp $^ \
		$(addprefix $(G5500)/,control.cpp hud.cpp protocol.cpp motion.cpp input.cpp calibration.cpp api.cpp live.cpp) \
		$(G5500)/src/shack-libs/rotator_core/ruckig/*.cpp -o build/test-bus-g5500
	./build/test-bus-g5500

build/test-serial-fixture: tests/serial_fixture.c $(CONTROL_SRC) src/panel.c src/motor_jog.c $(HEADERS) control/*.h control/build.mk
	@mkdir -p $(@D)
	$(CC) $(HOST_FLAGS) -DMOTOR_JOG=1 -DMOTOR_PANEL=1 -DMOTOR_JOG_MICROSTEPS=16 -DACTIVE_LOW_MASK=0 \
		-Icontrol $(CONTROL_SRC) src/panel.c src/motor_jog.c tests/serial_fixture.c -o $@
