"""Makes src/games/gta5/data/cipher-tables.bin, the tables of GTA V's archive cipher.

    python -I gta5_tables.py <CodeWalker source folder> <GTA V folder> <output file>

The game's archives are locked with a cipher ("NG") that needs 101 keys and 272 tables. They aren't
in GTA5.exe as it lies on the disk, but CodeWalker (github.com/dexyfex/CodeWalker) brings them along
as "magic.dat", locked with a key that only the game's own exe holds. This script unlocks that file
once and locks its contents again in a simpler way, so that 26Viewer can do without CodeWalker:

    AES-256 (ECB, key from GTA5.exe) over: u32 size of the plain data, then a zlib stream of
      101 x 272 bytes  the keys
      17 x 16 x 1024   the tables of the 17 rounds
      256              the table of the name hash that picks a key
      16               the key of the sound files (.awc)

The output is useless without a copy of the game, as CodeWalker's file is.
"""

import hashlib
import struct
import sys
import zlib
from pathlib import Path

AES_KEY_SHA1 = "a0796128a775720ac204d9819f68c172e3952c6d"
PLAIN_SIZE = 101 * 272 + 17 * 16 * 1024 + 256 + 16


def find_key(exe: bytes) -> bytes:
    """The game's AES key: the 32 bytes whose SHA-1 is known, on a multiple of 8."""
    view = memoryview(exe)
    for offset in range(0, len(exe) - 32, 8):
        if hashlib.sha1(view[offset:offset + 32]).hexdigest() == AES_KEY_SHA1:
            return exe[offset:offset + 32]
    raise SystemExit("this exe doesn't hold the key")


# ---- AES-256, plain and slow -------------------------------------------------


def _times2(value: int) -> int:
    return ((value << 1) ^ (0x1B if value & 0x80 else 0)) & 0xFF


def _multiply(a: int, b: int) -> int:
    result = 0
    while b:
        if b & 1:
            result ^= a
        a = _times2(a)
        b >>= 1
    return result


def _make_sbox() -> list[int]:
    box = [0x63] * 256
    p = q = 1
    while True:
        p ^= _times2(p)
        q ^= (q << 1) & 0xFF
        q ^= (q << 2) & 0xFF
        q ^= (q << 4) & 0xFF
        if q & 0x80:
            q ^= 0x09
        turned = q
        value = q
        for _ in range(4):
            turned = ((turned << 1) | (turned >> 7)) & 0xFF
            value ^= turned
        box[p] = value ^ 0x63
        if p == 1:
            return box


SBOX = _make_sbox()
INVERSE = [SBOX.index(value) for value in range(256)]
MUL = {factor: [_multiply(value, factor) for value in range(256)] for factor in (2, 3, 9, 11, 13, 14)}


def round_keys(key: bytes) -> list[bytes]:
    words = [key[i:i + 4] for i in range(0, 32, 4)]
    constant = 1
    for i in range(8, 60):
        word = words[i - 1]
        if i % 8 == 0:
            word = bytes(SBOX[b] for b in word[1:] + word[:1])
            word = bytes([word[0] ^ constant]) + word[1:]
            constant = _times2(constant)
        elif i % 8 == 4:
            word = bytes(SBOX[b] for b in word)
        words.append(bytes(a ^ b for a, b in zip(words[i - 8], word)))
    return [b"".join(words[i:i + 4]) for i in range(0, 60, 4)]


def _mix(state: list[int], factors: tuple[int, int, int, int]) -> list[int]:
    tables = [MUL.get(factor) for factor in factors]
    out = [0] * 16
    for column in range(0, 16, 4):
        for row in range(4):
            value = 0
            for i in range(4):
                byte = state[column + (row + i) % 4]
                value ^= tables[i][byte] if tables[i] else byte
            out[column + row] = value
    return out


def aes_decrypt(data: bytes, key: bytes) -> bytes:
    keys = round_keys(key)
    order = [0, 13, 10, 7, 4, 1, 14, 11, 8, 5, 2, 15, 12, 9, 6, 3]
    out = bytearray(data)
    for start in range(0, len(data) - 15, 16):
        state = [a ^ b for a, b in zip(data[start:start + 16], keys[14])]
        for number in range(13, -1, -1):
            state = [INVERSE[state[i]] ^ k for i, k in zip(order, keys[number])]
            if number:
                state = _mix(state, (14, 11, 13, 9))
        out[start:start + 16] = bytes(state)
    return bytes(out)


def aes_encrypt(data: bytes, key: bytes) -> bytes:
    keys = round_keys(key)
    order = [0, 5, 10, 15, 4, 9, 14, 3, 8, 13, 2, 7, 12, 1, 6, 11]
    out = bytearray(data)
    for start in range(0, len(data) - 15, 16):
        state = [a ^ b for a, b in zip(data[start:start + 16], keys[0])]
        for number in range(1, 15):
            state = [SBOX[state[i]] for i in order]
            if number < 14:
                state = _mix(state, (2, 3, 1, 1))
            state = [a ^ b for a, b in zip(state, keys[number])]
        out[start:start + 16] = bytes(state)
    return bytes(out)


# ---- CodeWalker's magic.dat ----------------------------------------------------


def joaat(data: bytes) -> int:
    value = 0
    for byte in data:
        value = (value + byte) & 0xFFFFFFFF
        value = (value + (value << 10)) & 0xFFFFFFFF
        value ^= value >> 6
    value = (value + (value << 3)) & 0xFFFFFFFF
    value ^= value >> 11
    return (value + (value << 15)) & 0xFFFFFFFF


def int32(value: int) -> int:
    """The number as C# keeps it in an int: it wraps round."""
    return (value + 0x80000000) % 0x100000000 - 0x80000000


class DotNetRandom:
    """System.Random of .NET with a seed: magic.dat is mixed with its numbers."""

    BIG = 0x7FFFFFFF

    def __init__(self, seed: int):
        seed = self.BIG if seed == -0x80000000 else abs(seed)
        numbers = [0] * 56
        last = int32(161803398 - seed)
        numbers[55] = last
        value = 1
        for i in range(1, 55):
            place = 21 * i % 55
            numbers[place] = value
            value = int32(last - value)
            if value < 0:
                value += self.BIG
            last = numbers[place]
        for _ in range(4):
            for i in range(1, 56):
                numbers[i] = int32(numbers[i] - numbers[1 + (i + 30) % 55])
                if numbers[i] < 0:
                    numbers[i] += self.BIG
        self.numbers = numbers
        self.first = 0
        self.second = 21

    def bytes(self, count: int) -> bytearray:
        out = bytearray(count)
        numbers = self.numbers
        for i in range(count):
            self.first = self.first + 1 if self.first < 55 else 1
            self.second = self.second + 1 if self.second < 55 else 1
            value = int32(numbers[self.first] - numbers[self.second])
            if value == self.BIG:
                value -= 1
            if value < 0:
                value += self.BIG
            numbers[self.first] = value
            out[i] = value & 0xFF
        return out


def unlock_magic(magic: bytes, key: bytes) -> bytes:
    seed = joaat(key)
    random = DotNetRandom(seed - 0x100000000 if seed >= 0x80000000 else seed)
    streams = [random.bytes(len(magic)) for _ in range(4)]
    mixed = bytes((m - a - b - c - d) & 0xFF for m, a, b, c, d in zip(magic, *streams))
    plain = zlib.decompressobj(-15).decompress(aes_decrypt(mixed, key))
    if len(plain) < PLAIN_SIZE:
        raise SystemExit(f"magic.dat holds {len(plain)} bytes, expected {PLAIN_SIZE}")
    return plain[:PLAIN_SIZE]


def main() -> None:
    if len(sys.argv) != 4:
        raise SystemExit(__doc__)
    codewalker, game, output = (Path(argument) for argument in sys.argv[1:])
    key = find_key((game / "GTA5.exe").read_bytes())
    plain = unlock_magic((codewalker / "CodeWalker.Core/Resources/magic.dat").read_bytes(), key)

    packed = struct.pack("<I", len(plain)) + zlib.compress(plain, 9)
    packed += bytes(-len(packed) % 16)
    locked = aes_encrypt(packed, key)
    if aes_decrypt(locked, key) != packed:
        raise SystemExit("the locked data doesn't unlock again")
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_bytes(locked)
    print(f"{output}: {len(locked)} bytes, holds {len(plain)}")


if __name__ == "__main__":
    main()
