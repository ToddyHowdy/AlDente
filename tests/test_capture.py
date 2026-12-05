"""Independent writer for protocol tests; does not need the game or Vulkan."""
import pathlib
import struct
import subprocess
import sys
import tempfile


def capture():
    header = struct.pack('<8s4I6f', b'ALDENTE1', 1, 3, 3, 1, 0, 3, 5, 0, 0, -1)
    vertices = b''.join(struct.pack('<11f', *p, 0, 1, 0, .6, .7, .8, 0, 0)
                        for p in [(0, 0, 0), (1, 0, 0), (0, 0, 1)])
    return header + vertices + struct.pack('<3I', 0, 1, 2)


def main():
    executable = sys.argv[1]
    valid = capture()
    with tempfile.TemporaryDirectory() as folder:
        path = pathlib.Path(folder) / 'test.ald'
        def run(data, expected, message):
            path.write_bytes(data)
            result = subprocess.run([executable, str(path)], text=True, capture_output=True)
            assert result.returncode == expected, (message, result.stdout, result.stderr)
            assert message in result.stdout + result.stderr, (message, result.stdout, result.stderr)
        run(valid, 0, 'Triangles: 1')
        run(valid, 0, 'Captured camera: yes')
        run(b'BADMAGIC' + valid[8:], 1, 'Not an Al Dente capture')
        run(valid[:8] + struct.pack('<I', 2) + valid[12:], 1, 'Unsupported capture version')
        run(valid[:12] + struct.pack('<I', 0xffffffff) + valid[16:], 1, 'Invalid capture counts')
        run(valid[:-1], 1, 'Capture length')
        run(valid + b'x', 1, 'Capture length')
        run(valid[:-4] + struct.pack('<I', 3), 1, 'Triangle index out of bounds')
        run(valid[:48] + struct.pack('<f', float('nan')) + valid[52:], 1, 'Non-finite')
    print('9 capture protocol checks passed')


if __name__ == '__main__':
    main()
