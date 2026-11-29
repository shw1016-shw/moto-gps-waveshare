import serial
import time
import sys

port = sys.argv[1] if len(sys.argv) > 1 else "COM3"
baud = int(sys.argv[2]) if len(sys.argv) > 2 else 115200
s = serial.Serial(port, baud, timeout=1)
time.sleep(0.5)
s.reset_input_buffer()
deadline = time.time() + 12
buf = b""
while time.time() < deadline:
    chunk = s.read(4096)
    if chunk:
        buf += chunk
    time.sleep(0.1)
print(buf.decode("utf-8", "replace"))
s.close()
