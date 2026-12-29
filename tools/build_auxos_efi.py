#!/usr/bin/env python3
"""Build AuxOsBoot.efi from an AuxiliaryOS APK or legacy boot v0 image.

An APK already contains a self-contained AArch64 UEFI kernel PE and is written
directly as AuxOsBoot.efi. A legacy boot image is appended to the loader.
The tablet performs the same conversion in the WebUI. This tool is the PC equivalent.
"""
import argparse
import hashlib
import json
import os
import struct
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
from package_auxos_boot import compact

DEFAULT_TEMPLATE = ROOT / 'artifacts/product/AuxOsBootTemplate.efi'


def align(value, alignment):
    return (value + alignment - 1) // alignment * alignment


def append_payload(template, payload):
    data = bytearray(template)
    if data[:2] != b'MZ' or len(data) < 0x40:
        raise ValueError('AuxOsBoot template is not a PE image')
    pe_offset = struct.unpack_from('<I', data, 0x3c)[0]
    if data[pe_offset:pe_offset + 4] != b'PE\0\0':
        raise ValueError('AuxOsBoot template has no PE signature')
    coff = pe_offset + 4
    sections = struct.unpack_from('<H', data, coff + 2)[0]
    optional_size = struct.unpack_from('<H', data, coff + 16)[0]
    optional = coff + 20
    if struct.unpack_from('<H', data, optional)[0] != 0x20b:
        raise ValueError('AuxOsBoot template is not PE32+')
    section_alignment = struct.unpack_from('<I', data, optional + 32)[0]
    file_alignment = struct.unpack_from('<I', data, optional + 36)[0]
    size_of_image = optional + 56
    table = optional + optional_size
    if not sections or sections > 96 or file_alignment < 0x200 or section_alignment < file_alignment:
        raise ValueError('Unsupported AuxOsBoot PE layout')

    records = []
    for index in range(sections):
        offset = table + index * 40
        virtual_size, virtual_address, raw_size, raw_offset = struct.unpack_from('<IIII', data, offset + 8)
        characteristics = struct.unpack_from('<I', data, offset + 36)[0]
        records.append((offset, virtual_size, virtual_address, raw_size, raw_offset, characteristics))
    # Append to the highest-VA section. The linker's last section is normally
    # .reloc, which is marked discardable but still mapped during LoadImage;
    # clear that flag so the payload cannot be discarded.
    last = max(records, key=lambda row: row[2] + max(row[1], row[3]))
    max_raw_end = max(row[4] + row[3] for row in records)
    offset, virtual_size, virtual_address, raw_size, raw_offset, characteristics = last
    if raw_offset + raw_size != max_raw_end:
        raise ValueError('AuxOsBoot payload section is not the last file data')
    data_end = raw_offset + raw_size
    if data_end > len(data):
        raise ValueError('AuxOsBoot template section is truncated')
    del data[data_end:]
    payload_offset = align(len(data), file_alignment)
    data.extend(b'\0' * (payload_offset - len(data)))
    data.extend(payload)
    raw_end = len(data)
    new_raw_size = align(raw_end - raw_offset, file_alignment)
    data.extend(b'\0' * (raw_offset + new_raw_size - len(data)))
    new_virtual_size = max(virtual_size, raw_end - raw_offset)
    struct.pack_into('<IIII', data, offset + 8, new_virtual_size, virtual_address, new_raw_size, raw_offset)
    struct.pack_into('<I', data, offset + 36, (characteristics | 0x40000000) & ~0x02000000)
    mapped_end = 0
    for index, row in enumerate(records):
        if row[0] == offset:
            end = virtual_address + max(new_virtual_size, new_raw_size)
        else:
            end = row[2] + max(row[1], row[3])
        mapped_end = max(mapped_end, end)
    struct.pack_into('<I', data, size_of_image, align(mapped_end, section_alignment))
    return bytes(data), {'payload_offset': payload_offset, 'payload_bytes': len(payload),
                         'image_bytes': len(data), 'size_of_image': struct.unpack_from('<I', data, size_of_image)[0]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path, help='AuxiliaryOS release APK or Android boot v0 image')
    parser.add_argument('-o', '--output', type=Path, required=True, help='Output AuxOsBoot.efi')
    parser.add_argument('--template', type=Path, default=DEFAULT_TEMPLATE,
                        help='AuxOsBootTemplate.efi built by ./build.sh uefi')
    parser.add_argument('--payload', type=Path,
                        help='Reuse an existing SUNUEFI-AUXv2 payload instead of converting source')
    args = parser.parse_args()
    if args.payload:
        payload = args.payload.read_bytes()
        record = {'source': str(args.payload), 'payload_bytes': len(payload),
                  'payload_sha256': hashlib.sha256(payload).hexdigest()}
    else:
        if not args.source.is_file():
            raise SystemExit('AuxiliaryOS source image is missing: ' + str(args.source))
        # ESP capacity is ample; keep the raw Image and skip the LZMA encoder.
        payload, record = compact(args.source)
        record['source'] = str(args.source)
    if not payload or len(payload) > 64 * 1024 * 1024:
        raise SystemExit('AuxOS payload size is invalid')
    if record.get('direct_efi'):
        result = payload
        layout = {'payload_offset': 0, 'payload_bytes': len(payload), 'image_bytes': len(payload)}
    else:
        template = args.template.read_bytes()
        result, layout = append_payload(template, payload)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_bytes(result)
    print(json.dumps({
        'output': str(args.output),
        'bytes': len(result),
        'sha256': hashlib.sha256(result).hexdigest(),
        'payload_sha256': hashlib.sha256(payload).hexdigest(),
        'source_sha256': record.get('source_sha256'),
        'direct_efi': bool(record.get('direct_efi')),
        'layout': layout,
    }, indent=2))


if __name__ == '__main__':
    main()
