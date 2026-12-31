#!/usr/bin/env python3
"""
Host-side UDP round-trip verification tool for eth_cli_demo.
Sends 20 sequenced binary payloads to the board's UDP echo port (1234),
verifies every returned byte for bit-exact integrity, and prints RTT in ms.
"""
import socket
import sys
import time

# Target board IP (static or DHCP-assigned) and echo port (default 1234)
target_ip = sys.argv[1] if len(sys.argv) > 1 else "192.168.1.50"
target_port = int(sys.argv[2]) if len(sys.argv) > 2 else 1234

sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
sock.settimeout(2.0)

print(f"Testing UDP round-trip echo against {target_ip}:{target_port} ...")
passed = 0
for seq in range(1, 21):
    # Combine an ASCII sequence header with a 64-byte binary ramp (0x00..0x3F)
    # to catch any RMII dibit swapping, CRC corruption, or byte-lane errors
    payload = f"SF2-DP83848-RMII-SEQ-{seq:03d}-".encode() + bytes(range(64))
    t0 = time.perf_counter()
    sock.sendto(payload, (target_ip, target_port))
    data, addr = sock.recvfrom(2048)
    rtt_ms = (time.perf_counter() - t0) * 1000.0
    if data != payload:
        raise RuntimeError(f"Payload mismatch at seq {seq}: got {len(data)} bytes")
    print(f"[{seq:02d}/20] {len(data)} bytes echoed from {addr[0]}:{addr[1]} in {rtt_ms:.2f} ms")
    passed += 1

print(f"\nPASS: {passed}/20 UDP packets echoed with 0 bit errors.")