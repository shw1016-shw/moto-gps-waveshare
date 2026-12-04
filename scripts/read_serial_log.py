import sys
import time
import serial

PORT = "COM3"
BAUD = 115200
SECONDS = 20

ser = serial.Serial()
ser.port = PORT
ser.baudrate = BAUD
# Do not assert DTR/RTS: on ESP32 dev boards they feed the auto-reset
# circuit and would reboot the device into the bootloader.
ser.dtr = False
ser.rts = False
ser.timeout = 1

try:
    ser.open()
except Exception as exc:
    print(f"OPEN FAILED: {exc}")
    sys.exit(1)

print(f"reading {PORT} for {SECONDS}s ...")
deadline = time.time() + SECONDS
buffer = b""
while time.time() < deadline:
    chunk = ser.read(4096)
    if chunk:
        buffer += chunk

ser.close()
text = buffer.decode("utf-8", errors="replace")
out = r"C:\Users\PRECISION\WorkBuddy\2026-11-03-17-05-25\moto-gps\scripts\serial_capture_full.txt"
with open(out, "w", encoding="utf-8") as f:
    f.write(text)
print(f"saved {len(text)} chars to {out}")
keywords = ["clock synced", "TimeSync", "time_sync", "epoch", "phone message", "type=", "connect", "handshake", "session", "subscribe"]
hits = [k for k in keywords if k.lower() in text.lower()]
print(f"\n=== keyword hits: {hits} ===")
