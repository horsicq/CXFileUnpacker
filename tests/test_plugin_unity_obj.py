#!/usr/bin/env python3
"""Check OBJ export of two Unity vertex streams and validated triangle indices."""
import pathlib
import struct
import subprocess
import sys
import tempfile


def mesh(big, index_width, *, invalid_index=False, nonfinite=False, compressed=False, external=False, topology=0):
    endian = ">" if big else "<"
    data = bytearray(struct.pack(endian + "I", 4) + b"Mesh")
    data += struct.pack(endian + "I6I", 1, index_width, 3, topology, 1, 1, 3)
    data += bytes(24)  # SubMesh bounding box
    data += bytes(36)  # Empty blend shapes and bone tables, root bone hash
    indices = struct.pack(endian + ("4H" if index_width == 2 else "4I"), 65535, 0, 1, 99 if invalid_index else 2)
    data += bytes([compressed, 1, 0, 0]) + struct.pack(endian + "II", index_width // 4, len(indices)) + indices
    data += bytes(-len(data) % 4)
    vertices = b"".join(struct.pack(endian + "3f", *pos) for pos in [(0, 0, 0), (float("inf") if nonfinite else 1, 0, 0), (2, 1, 0), (3, 0, 1)])
    # Separate positions and normals/UV. Normals are SNorm8; UVs are Half.
    vertices += b"".join(bytes([127, 0, 0, 0]) + struct.pack(endian + "2e", u, v)
                         for u, v in [(0, 0), (1, 0), (0, 1), (0.5, 0.5)])
    channels = bytes([0, 0, 0, 3, 1, 0, 3, 4, 0, 0, 0, 0, 0, 0, 0, 0, 1, 4, 1, 2])
    data += struct.pack(endian + "II", 4, 5) + channels + struct.pack(endian + "I", 0 if external else len(vertices))
    return bytes(data + (b"" if external else vertices))


def packed_mesh(big, index_width, *, invalid_bits=False):
    endian = ">" if big else "<"

    def vector(items=(), bits=0, limits=None):
        value = sum(n << (i * bits) for i, n in enumerate(items))
        data = value.to_bytes((len(items) * bits + 7) // 8, "little")
        header = struct.pack(endian + "I", len(items))
        if limits is not None:
            header += struct.pack(endian + "2f", *limits)
        return header + struct.pack(endian + "I", len(data)) + data + bytes(-len(data) % 4) + bytes([bits, 0, 0, 0])

    data = struct.pack(endian + "I", 4) + b"Mesh"
    data += struct.pack(endian + "I6I", 1, index_width, 3, 0, 1, 1, 3) + bytes(24)
    data += bytes(36) + bytes([1, 1, 0, 0])
    data += struct.pack(endian + "IIIII", index_width // 4, 0, 0, 0, 0)
    points = tuple(v for xyz in ((0, 0, 0), (1, 0, 0), (2, 1, 0), (3, 0, 1)) for v in xyz)
    vectors = [vector(points, 2, (3, 0)), vector((0, 0, 3, 0, 0, 3, 2, 2), 2, (1.5, 0)),
               vector((0,) * 8, 0, (0, 0)), vector(limits=(0, 0)), vector(), vector((1, 1, 0, 1), 1),
               vector(), vector(limits=(0, 0)), vector(), vector((0, 0, 1, 2), 2)]
    if invalid_bits:
        vectors[0] = vectors[0][:-4] + bytes([33, 0, 0, 0])
    return data + b"".join(vectors) + struct.pack(endian + "I", 5)  # UV0, two components


def streamed_mesh(big, index_width, major, minor, reference, size, offset):
    endian = ">" if big else "<"
    data = mesh(big, index_width, external=True)
    data += bytes(5 * 20 + 5 * 12 + 4)  # Empty float/int packed vectors and UV layout.
    data += bytes(32 if (major, minor) >= (2022, 1) else 28)  # Bounds and usage/cooking options.
    data += struct.pack(endian + "I", 3) + b"abc\0"  # Aligned convex collision data.
    data += bytes(12)  # Empty triangle collision data and mesh metrics.
    data += struct.pack(endian + ("QII" if major >= 2020 else "III"), offset, size, len(reference))
    return data + reference + bytes(-len(reference) % 4)


def asset(big, payloads, major, minor, classes=None):
    endian = ">" if big else "<"
    classes = classes or [43] * len(payloads)
    types = sorted(set(classes))
    meta = bytearray(f"{major}.{minor}.8f1\0".encode("ascii") + struct.pack(endian + "IBI", 19, 0, len(types)))
    for class_id in types:
        meta += struct.pack(endian + "iBH", class_id, 0, 0xFFFF) + bytes(16)
    meta += struct.pack(endian + "I", len(payloads))
    offset = 0
    for i, payload in enumerate(payloads):
        meta += bytes(-len(meta) % 4)
        meta += struct.pack(endian + "qQII", i + 1, offset, len(payload), types.index(classes[i]))
        offset += len(payload)
    meta += bytes(13)
    padding = bytes(-len(meta) % 16)
    data_offset = 48 + len(meta) + len(padding)
    header = struct.pack(">IIIIB3xIQQQ", 0, 0, 22, 0, big, len(meta), data_offset + offset, data_offset, 0)
    return bytes(header + meta + padding + b"".join(payloads))


def run(exe, *args):
    proc = subprocess.run([exe, *map(str, args)], capture_output=True, timeout=30)
    assert proc.returncode == 0, (args, proc.returncode, proc.stdout, proc.stderr)
    return proc.stdout


def main():
    exe = str(pathlib.Path(sys.argv[1]).resolve())
    expected = ["v 0 0 0", "v -1 0 0", "v -2 1 0", "v -3 0 1", "vt 0 0", "vt 1 0", "vt 0 1", "vt 0.5 0.5"]
    expected += ["vn -1 0 0"] * 4 + ["g submesh_0", "f 4/4/4 3/3/3 2/2/2"]
    with tempfile.TemporaryDirectory(prefix="xfu-unity-obj-") as temp:
        root = pathlib.Path(temp)
        source = root / "mesh.assets"
        sidecar = root / "mesh.assets.resS"
        for i, (big, index_width, major, minor) in enumerate(((False, 2, 2019, 4), (True, 4, 2022, 3))):
            raw = mesh(big, index_width)
            vertex_data = raw[len(mesh(big, index_width, external=True)):]
            sidecar.write_bytes(bytes(29) + vertex_data)
            name = b"mesh.assets.resS" if i == 0 else b"archive:/mesh.assets/mesh.assets.resS"
            streamed = streamed_mesh(big, index_width, major, minor, name, len(vertex_data), 29)
            fallback = [mesh(big, index_width, **kw) for kw in ({"invalid_index": True}, {"nonfinite": True}, {"compressed": True},
                                                                {"external": True}, {"topology": 1})]
            fallback.append(packed_mesh(big, index_width, invalid_bits=True))
            fallback += [streamed_mesh(big, index_width, major, minor, name, len(vertex_data), 30),
                         streamed_mesh(big, index_width, major, minor, b"../mesh.assets.resS", len(vertex_data), 29)]
            endian = ">" if big else "<"
            mesh_filter = struct.pack(endian + "iqiq", 0, 0, 0, 1)
            filter_fallback = [struct.pack(endian + "iqiq", 0, 0, file_id, path_id)
                               for file_id, path_id in ((1, 1), (0, 4), (0, 999))]
            payloads = [raw, packed_mesh(big, index_width), streamed] + fallback
            filter_index = len(payloads)
            source.write_bytes(asset(big, payloads + [mesh_filter] + filter_fallback, major, minor,
                                     [43] * filter_index + [33] * 4))
            listing = run(exe, "l", source)
            assert b"0000-object-0.obj" in listing, listing
            run(exe, "t", source)
            output = root / f"out{i}"
            run(exe, "x", source, "-o" + str(output))
            assert (output / "0000-object-0.obj").read_text(encoding="ascii").splitlines() == expected
            packed_expected = expected[:4] + ["vt 0 0", "vt 1.5 0", "vt 0 1.5", "vt 1 1"] + ["vn 0 0 1", "vn 0 0 1", "vn 0 0 -1", "vn 0 0 1"] + expected[-2:]
            assert (output / "0001-object-1.obj").read_text(encoding="ascii").splitlines() == packed_expected
            assert (output / "0002-object-2.obj").read_text(encoding="ascii").splitlines() == expected
            for j, data in enumerate(fallback, 3):
                assert (output / f"{j:04d}-object-{j}.bin").read_bytes() == data
            assert (output / f"{filter_index:04d}-object-{filter_index}.obj").read_text(encoding="ascii").splitlines() == expected
            for j, data in enumerate(filter_fallback, filter_index + 1):
                assert (output / f"{j:04d}-object-{j}.bin").read_bytes() == data
            sidecar.unlink()
            assert b"0002-object-2.bin" in run(exe, "l", source)
    print("Unity Mesh OBJ tests passed")


if __name__ == "__main__":
    main()
