import serial
import time

s = serial.Serial("COM3", 115200, timeout=0.3)
# 通过 RTS 脉冲击发 ESP32 复位
s.setRTS(True)
time.sleep(0.2)
s.setRTS(False)
s.reset_input_buffer()
deadline = time.time() + 15
buf = b""
while time.time() < deadline:
    chunk = s.read(4096)
    if chunk:
        buf += chunk
    time.sleep(0.05)
text = buf.decode("utf-8", "replace")
# 只打印关键行
for line in text.splitlines():
    low = line.lower()
    if any(k in low for k in ("ble", "advert", "gap", "phone", "moto", "ready", "wait", " NimBLE", "gatt", "bridge", "ble_nav")):
        print(line)
s.close()
