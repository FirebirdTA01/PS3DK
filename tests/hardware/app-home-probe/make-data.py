#!/usr/bin/env python3
"""Make the app-home-probe's data directory: usage make-data.py <dir>.

Byte i of a file whose name has length L is (i * 7 + L) & 0xff, so the probe can check every byte:
  Data/big.bin   3 MiB (read in pieces, with seeks)
  Data/sub/      a directory
  Mossbrook.ini  4096 bytes
"""
import os
import sys


def write(path, size):
    name = os.path.basename(path)
    with open(path, 'wb') as f:
        f.write(bytes(((i * 7 + len(name)) & 0xff) for i in range(size)))


def main():
    if len(sys.argv) != 2:
        sys.exit('usage: make-data.py <dir>')
    root = sys.argv[1]
    os.makedirs(os.path.join(root, 'Data', 'sub'), exist_ok=True)
    write(os.path.join(root, 'Data', 'big.bin'), 3 << 20)
    write(os.path.join(root, 'Mossbrook.ini'), 4096)
    print(f'app-home-probe data in {root}')


if __name__ == '__main__':
    main()
