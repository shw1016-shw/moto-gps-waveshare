import serial
import time
import subprocess

# 用 esptool 触发硬复位（flash_id 结尾会 hard reset）
cmd = [
    "python", "-m", "esptool", "--chip", "esp32s3", "--port", "COM3", "flash_id"
]
subprocess.run(cmd, capture_output=True, timeout=60)

# 立刻打开串口抓启动日志
s = serial.Serial("COM3", 115200, timeout=0.3)
s.reset_input_buffer()
deadline = time.time() + 18
buf = b""
while time.time() < deadline:
    chunk = s.read(4096)
    if chunk:
        buf += chunk
    time.sleep(0.05)
text = buf.decode("utf-8", "replace")
for line in text.splitlines():
    low = line.lower()
    if any(k in low for k in (
        "ble", "advert", "gap", "phone", "moto", "ready", "wait",
        "gatt", "bridge", "nimble", "error", "warn", "app_main", "starting",
    )):
        print(line)
s.close()
