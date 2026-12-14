"""Validate on-disk PLD2 output of test_distant_terrain_phase1.lua, including edit/reload."""
import argparse
from pathlib import Path
from struct import Struct
from zlib import decompress

HEADER = Struct("<9I")
NODE = Struct("<hhHBBII")
SPAN = Struct("<HHhhIBB")
NODES = 21845
EMPTY = -257

def node_index(x, z, step):
    side = 512 // step
    return (side * side - 1) // 3 + (z % 512 // step) * side + x % 512 // step

class Tile:
    def __init__(self, directory, rx, rz):
        raw = directory / f"{rx}_{rz}.raw"
        source = raw.read_bytes()
        encoded = raw.with_suffix(".raw.lod").read_bytes()
        magic, version, sampler, key, raw_size, lo, hi, count, segments = HEADER.unpack_from(encoded)
        assert (magic, version, sampler, key, raw_size, count) == (0x32444C50, 2, 1, rx + rz * 64, len(source), NODES)
        if len(source) > 1040 and int.from_bytes(source[10:14], "little") == len(source)-14:
            assert (hi << 32 | lo) == int.from_bytes(source[-8:], "little")
        payload = decompress(encoded[HEADER.size:])
        split = NODES * NODE.size
        assert len(payload) == split + segments * SPAN.size
        self.nodes = list(NODE.iter_unpack(payload[:split]))
        # All seven ancestor levels must agree with their four final child cells after an edit.
        for step in (8, 16, 32, 64, 128, 256, 512):
            half = step // 2
            for z in range(0, 512, step):
                for x in range(0, 512, step):
                    children = [self.nodes[node_index(x + dx, z + dz, half)]
                                for dz in (0, half) for dx in (0, half)]
                    parent = self.nodes[node_index(x, z, step)]
                    occupied = sorted((n[0], max(1, n[6] >> 24)) for n in children if n[0] != EMPTY)
                    height = EMPTY
                    target = (3 * sum(w for _, w in occupied) + 3) // 4
                    for h, weight in occupied:
                        height = h
                        target -= weight
                        if target <= 0:
                            break
                    assert (parent[0], parent[1]) == (height, max(n[1] for n in children)), (rx, x, z, step)
                    assert parent[6] >> 24 == (sum(n[6] >> 24 for n in children) + 2) // 4
        self.spans = {}
        for cell, mask, bottom, top, color, material, light in SPAN.iter_unpack(payload[split:]):
            assert bottom <= top and mask and cell < 128 * 128
            self.spans.setdefault(cell, []).append((mask, bottom, top, material, light, color))
        assert all(len(records) <= 16 * 3 for records in self.spans.values())
        self.size = len(encoded)
        self.count = segments

    def materials(self, x, z):
        x, z = x % 512, z % 512
        mask = 1 << ((x % 4) + 4 * (z % 4))
        spans = self.spans.get((z // 4) * 128 + x // 4, [])
        return [(bottom, top, flags, light, color) for bits, bottom, top, flags, light, color in spans if bits & mask]

    def at(self, x, z):
        return [row[:3] for row in self.materials(x, z)]

def main():
    args = argparse.ArgumentParser()
    args.add_argument("region_directory", type=Path)
    args.add_argument("--edited", action="store_true")
    opts = args.parse_args()
    tiles = {rx: Tile(opts.region_directory, rx, 37) for rx in (37, 38)}
    def at(x, z):
        return tiles[x//512].at(x, z)
    for x in [19454,19455,19456,19457,19458,19459]:
        spans = at(x, 19192)
        if opts.edited and x in (19455,19456):
            assert all(not (lo <= 45 <= hi) for lo,hi,_ in spans), (x,spans)
        else:
            assert any(lo <= 45 <= hi for lo,hi,_ in spans), (x,spans)
        assert any(lo <= 17 <= hi and flags & 1 for lo,hi,flags in spans), (x,spans)
        assert not any(lo <= 35 <= hi for lo,hi,_ in spans), (x,spans)
        tower = x in (19457,19458) and not opts.edited
        assert any(lo <= 100 <= hi for lo,hi,_ in spans) == tower, (x,spans)
    island = at(19456,19217)
    assert any(lo==86 and hi==90 for lo,hi,_ in island), island
    assert not any(lo <= 65 <= hi for lo,hi,_ in island), island
    for x, cap in ((19450, 64), (19462, 65)):
        tile = tiles[x // 512]
        lamp = tile.materials(x, 19194)
        assert [row[:2] for row in lamp if row[3]] == [(64, cap)], lamp
        assert any(row[:4] == (45, 63, 0, 0) for row in lamp), lamp
        assert any(lo <= 17 <= hi and flags & 1 for lo, hi, flags in at(x, 19194)), lamp
        assert any(lo <= 16 <= hi and not flags & 1 for lo, hi, flags in at(x, 19194)), lamp
        control = tile.materials(x + 1, 19194)
        assert any(row[:4] == (45, 63, 0, 0) for row in control) and not any(row[3] for row in control), control
    building = tiles[38].materials(19466, 19194)
    assert (60, 61, 0, 0, 0xffbb6644) in building, building
    assert (45, 59, 0, 0, 0xffeeeedd) in building, building
    for rx,tile in tiles.items():
        print(f"{rx}_37: {tile.count} spans, {len(tile.spans)} detailed cells, {tile.size} bytes")
if __name__=="__main__":
    main()
