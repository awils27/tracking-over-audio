"""Stands in for a camera tracker: sends FreeD D1 with a slow pan. Usage: fake_tracker.py [HOST:PORT] [RATE_HZ]"""
import math, socket, sys, time

host, port = (sys.argv[1] if len(sys.argv) > 1 else '127.0.0.1:40000').rsplit(':', 1)
rate = float(sys.argv[2]) if len(sys.argv) > 2 else 60000 / 1001
out = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
start, n = time.perf_counter(), 0
while True:
    t = n / rate
    time.sleep(max(0, start + t - time.perf_counter()))
    pan = 45 * math.sin(t)                                      # degrees
    counts = [pan * 32768, 0, 0, 0, 0, 150 * 640, n % 4096, 0]  # pan tilt roll, X Y Z (cm), zoom focus
    packet = bytes([0xD1, 1]) + b''.join((round(c) & 0xFFFFFF).to_bytes(3, 'big') for c in counts) + bytes(2)
    out.sendto(packet + bytes([(0x40 - sum(packet)) & 255]), (host, int(port)))
    n += 1
