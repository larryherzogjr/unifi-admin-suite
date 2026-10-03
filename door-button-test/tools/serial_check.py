"""Bounded USB bench check; no network or real door actions."""
import argparse
import time
import serial

parser = argparse.ArgumentParser()
parser.add_argument("port")
args = parser.parse_args()
with serial.Serial(args.port, 115200, timeout=0.25) as port:
    # Reset to capture the startup banner; leave boot strap deasserted.
    port.dtr = False
    port.rts = True
    time.sleep(0.1)
    port.rts = False
    start = time.monotonic()
    sent = False
    transcript = bytearray()
    while time.monotonic() - start < 9:
        transcript.extend(port.read(4096))
        if not sent and time.monotonic() - start > 2:
            port.write(b"sorgbtos")  # End with all outputs off, demo disabled.
            sent = True
    output = transcript.decode("utf-8", errors="replace")
    print(output)
    expected = ["DOOR BUTTON BENCH TEST v1", "button=released",
                "LED command: r", "LED command: g", "LED command: b",
                "LOCAL DEMO enabled", "demo=OFF", "presses=0"]
    missing = [item for item in expected if item not in output]
    if missing:
        raise SystemExit(f"Serial check failed: missing {missing}")
    print("PASS: boot banner, disconnected input, serial commands. Physical LEDs not yet tested.")
