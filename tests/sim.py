"""Run the actual RX HEX in uCsim. This checks MCS-51 code, not STC peripherals."""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

base = Path(sys.argv[1])
jog = "--jog" in sys.argv[2:]
microstep = "--microstep" in sys.argv[2:]
isolated_j6 = "--isolated-j6" in sys.argv[2:]
motor = microstep or jog or "--motor" in sys.argv[2:]
symbols = base.with_suffix(".map").read_text()


def address(symbol):
    match = re.search(r"^\s*(?:C:\s*)?([0-9A-Fa-f]+)\s+_" + symbol + r"\s", symbols, re.M)
    if not match:
        raise SystemExit(f"Missing symbol {symbol}")
    return int(match[1], 16)


diag = address("diagnostic")
loop = address("diagnostic_poll")
commands = [
    f'file "{base}.hex"',
    # Seed STC-specific registers that a generic 8052 does not model.
    "set memory sfr 0x93 0xff 0 0xff 0",
    "set memory sfr 0xb1 0xfc 0 0xff 0",
    "set memory sfr 0xa2 0xc0",
    "set memory sfr 0x8e 0x01",
    # The generic C52 aliases P5 with T2CON. Leave its Timer 2 stopped.
    "set memory sfr 0xc8 0x03 0xff 0x01",
]
# SBUF, P0 and IAP must stay untouched in both RX profiles.
protected = (0x80, 0x99, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7)
if not motor:
    protected += (0xa0, 0xc0, 0x95, 0x96, 0xb3, 0xb4, 0xf1, 0xf7, 0xba)
for addr in protected:
    commands.append(f"break sfr w {addr:#x}")

expected = []


def check(mem, addr, value):
    expr = f"{mem}[{addr:#x}]"
    check_expression(expr, value)


def check_expression(expr, value):
    commands.append(f"expression /0 {expr}")
    expected.append((expr, value))


def check_rx():
    # At 24 MHz, inspect LED1 inside each phase with time to spare.
    commands.extend(("set hardware port[0] 0xff", "step 350000"))
    check("sfr", 0xc8, 0x13)
    check("sfr", 0xc9, 0xef)
    check("sfr", 0xca, 0x11)
    commands.append("step 450000")
    check("sfr", 0xc8, 0x03)
    commands.extend(("set hardware port[0] 0xf9", "step 30000"))
    check("sfr", 0xc8, 0x13)
    commands.append("step 170000")
    check("sfr", 0xc8, 0x03)

    # Stop on a loop boundary so intermediate stores during a sample are invisible.
    for raw in (15, 14, 12, 3, 0, 15):
        commands.extend((f"set hardware port[0] {0xe1 | (raw << 1):#x}",
                         "step 24000", f"break {loop:#x}", "run", f"clear {loop:#x}"))
        for addr, value in ((0xb0, 0xfb), (0xb1, 0xf9), (0xb2, 4), (0x93, 255),
                            (0x94, 0), (0xa2, 0), (0x98, 0x50), (0x89, 1),
                            (0x8e, 0x15), (0xd6, 0xfd), (0xd7, 0x8f)):
            check("sfr", addr, value)
        active = 15 ^ raw
        conflict = int((raw & 3) == 0) + 2 * int((raw & 12) == 0)
        for offset, value in enumerate((raw, 15, active, active, conflict)):
            check("iram", diag + offset, value)

    commands.extend(("set memory sfr 0x98 0x51", "step 4000"))
    check("iram", diag + 10, 1)
    check("sfr", 0x98, 0x50)
    check("sfr", 0xb0, 0xfb)


def check_motor():
    channels = ((0xfc48, 61), (0xffb8, 121), (0xffc0, 181), (0xffc8, 241))
    active_low = 0 if jog else 15

    def set_limits(pressed, instructions):
        port = 0xe1 | ((pressed ^ active_low) << 1)
        commands.extend((f"set hardware port[0] {port:#x}", f"step {instructions}"))

    def check_outputs(enabled, phase, mask=15):
        check("sfr", 0xf7, 0x11 if enabled or jog else 0)
        check("sfr", 0xba, 0x11)
        check("sfr", 0xa0, 0xf1)
        check("sfr", 0xb0, 0x7b)
        check("sfr", 0xc0, 0xe1 | (phase << 1))
        for bit, (register, _) in enumerate(channels):
            check("xram", register + 4, 0x80 if enabled and mask & (1 << bit) else 0)

    def run_to_call(name):
        # A bounded step catches a missing transition without blocking the simulator.
        entry = address(name)
        commands.extend((f"break {entry:#x}", "step 800000", f"clear {entry:#x}", "step 2000"))

    commands.extend(("set memory sfr 0x95 0xff 0x01", "set memory sfr 0xb3 0xff 0x01",
                     "set memory sfr 0xc0 0xff", "set memory sfr 0xba 0x11"))
    set_limits(1, 320000)
    check_outputs(False, 0)
    check("sfr", 0xf1, 0x0c)
    for register, value in ((0x95, 0xf1), (0x96, 0x0f), (0xb1, 0x79),
                            (0xb2, 0x84), (0xb3, 0xe1), (0xb4, 0x1f)):
        check("sfr", register, value)
    for counter in (0xffa0, 0xfc00):
        for offset, value in ((0, 0x04), (1, 0xaf), (2, 0), (6, 0)):
            check("xram", counter + offset, value)
    for register, falling_edge in channels:
        if jog:
            falling_edge = 361
        for offset, value in ((0, falling_edge >> 8), (1, falling_edge & 255),
                              (2, 0), (3, 1), (5, 0)):
            check("xram", register + offset, value)

    # Releasing a switch held at boot is not a start gesture.
    set_limits(0, 320000)
    check_outputs(False, 0)
    set_limits(10 if jog else 1, 24000)
    set_limits(0, 24000)
    check_outputs(False, 0)
    if jog:
        run_to_call("board_motor_set_pwm_mask")
        check_outputs(True, 0)
        run_to_call("board_motor_set_pwm_mask")
        check_outputs(True, 0, 9)
        run_to_call("board_motor_set_phase")
        check_outputs(True, 6, 9)
        run_to_call("board_motor_set_pwm_mask")
        check_outputs(True, 6)

        set_limits(1, 24000)
        check("sfr", 0xf7, 0x11)
        check("xram", 0xfc4c, 0)
        check("xram", 0xffbc, 0)
        check_expression("(xram[0xffc4]|xram[0xffcc])", 0x80)
        check_expression("(sfr[0xc0]&6)", 4)
        set_limits(5, 24000)
        for register, _ in channels:
            check("xram", register + 4, 0)
        set_limits(0, 320000)
        check("sfr", 0xf7, 0x11)
        for register, _ in channels:
            check("xram", register + 4, 0)
        return

    run_to_call("board_motor_set_phase")
    check_outputs(False, 15)
    run_to_call("board_motor_start_pwm")
    check_outputs(True, 15)
    run_to_call("board_motor_stop_pwm")
    check_outputs(False, 15)
    run_to_call("board_motor_start_pwm")
    check_outputs(True, 6)
    set_limits(8, 24000)
    check_outputs(False, 6)
    set_limits(0, 320000)
    check_outputs(False, 6)


def check_microstep():
    channels = (0xfc48, 0xffb8, 0xffc0, 0xffc8)
    falling_edge = 211
    tick = 60000

    def inputs(pressed):
        commands.append(f"set hardware port[0] {0xe1 | (pressed << 1):#x}")

    def advance(ticks):
        nonlocal tick
        tick = (tick + ticks) & 0xffff
        # Feed T0 stamps explicitly. A C52 instruction takes 12 clocks here,
        # so real-time scheduling is tested on the host and later on STC.
        commands.extend((f"set memory sfr 0x8a {tick & 255:#x}",
                         f"set memory sfr 0x8c {tick >> 8:#x}", "step 6000"))

    def outputs(phase, widths):
        check("sfr", 0xf7, 0x11)
        check("sfr", 0xba, 0x11)
        check("sfr", 0xa0, 0xe1)
        check("sfr", 0xb0, 0x7f if isolated_j6 else 0x7b)
        check("sfr", 0xc0, 0xe1 | (phase << 1))
        for register, width in zip(channels, widths):
            check("xram", register + 4, 0x80 if width else 0)
            if width:
                check("xram", register + 3, falling_edge - width)

    commands.extend(("set memory sfr 0xc0 0xff", "set memory sfr 0xba 0x11"))
    inputs(1)
    commands.extend(("step 12000", "set memory sfr 0x88 0"))
    advance(24000)
    outputs(0, (0, 0, 0, 0))
    check("sfr", 0x8e, 0x95)  # Timer 0 at SYSCLK and UART at Timer 2
    check_expression("sfr[0x95]&0x10", 0)
    check_expression("sfr[0x96]&0x10", 0x10)
    for counter in (0xffa0, 0xfc00):
        for offset, value in ((0, 1), (1, 0x2b), (2, 3), (6, 0)):
            check("xram", counter + offset, value)
    for register in channels:
        check("xram", register, 0)
        check("xram", register + 1, falling_edge)
        check("xram", register + 2, 0)

    inputs(0)
    for _ in range(5):
        advance(24000)
    advance(240)
    outputs(0, (0, 0, 0, 0))
    inputs(10)
    for _ in range(5):
        advance(24000)
    advance(240)  # Keep the raw input pressed until motion sees the stable edge.
    inputs(0)
    for _ in range(5):
        advance(24000)
    advance(240)  # Foreground motion sees the debounced release on its next poll.

    for _ in range(100):
        advance(48000)
    outputs(13, (0, 0, 0, 0))
    advance(48000)
    advance(24000)
    outputs(13, (120, 0, 120, 0))
    for _ in range(125):
        advance(48000)
    outputs(13, (119, 12, 119, 12))
    for _ in range(15):
        advance(10000)
    outputs(13, (0, 120, 0, 120))
    advance(6000)
    outputs(13, (0, 120, 0, 120))
    advance(666)
    outputs(8, (0, 120, 0, 120))
    advance(3334)
    outputs(8, (12, 119, 12, 119))

    inputs(1)
    advance(240)
    outputs(8, (0, 0, 12, 119))
    inputs(5)
    advance(240)
    outputs(8, (0, 0, 0, 0))


if microstep:
    check_microstep()
elif motor:
    check_motor()
else:
    check_rx()
commands.append("quit")
with tempfile.NamedTemporaryFile("w", suffix=".cmd") as script:
    script.write("\n".join(commands) + "\n")
    script.flush()
    result = subprocess.run(["s51", "-b", "-q", "-t", "C52", "-X", "24M", "-C", script.name],
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                            text=True, timeout=10, check=True)
log = result.stdout
actual = [int(x, 16) for x in re.findall(r"^0x([0-9a-fA-F]{8})$", log, re.M)]
if "Event break" in log or len(actual) != len(expected):
    raise SystemExit(log)
for (name, want), got in zip(expected, actual):
    if want != got:
        raise SystemExit(f"{name} expected {want:#x}, got {got:#x}")
print(f"OK s51: {len(actual)} checks, {base.name} HEX, no write watchpoint hit")
