"""先打开串口抓流, 再用 RTS/DTR 时序复位 USB-Serial-JTAG, 抓完整启动日志."""
import serial
import time
import sys

PORT = "COM3"
BAUD = 115200
CAPTURE_SECONDS = 30

s = serial.Serial(PORT, BAUD, timeout=0.2)
s.reset_input_buffer()

# USB-Serial-JTAG 复位时序 (同 esptool usb_jtag_serial_reset):
# DTR=False, RTS=True -> RTS=False 让芯片退出下载模式复位运行
s.dtr = False
s.rts = True
time.sleep(0.1)
s.rts = False
print("=== 复位完成, 抓取启动日志 ===", flush=True)

deadline = time.time() + CAPTURE_SECONDS
buf = b""
while time.time() < deadline:
    chunk = s.read(8192)
    if chunk:
        buf += chunk
s.close()

text = buf.decode("utf-8", "replace")
seen = set()
for line in text.splitlines():
    low = line.lower()
    # 过滤心跳噪音
    if "gatt procedure initiated" in low and "att_handle" in low:
        continue
    if not line.strip():
        continue
    print(line)
print("=== 抓取结束 ===")
