#!/usr/bin/env python3
"""Build the on-device AuxOsBoot EFI converter and verify its host output."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
ZLIB = ('adler32.c', 'crc32.c', 'inflate.c', 'inftrees.c', 'inffast.c', 'zutil.c')
ZLIB_DIR = ROOT / 'upstream/simple-init/libs/zlib'
LIBMD_DIR = ROOT / 'upstream/simple-init/libs/libmd'
SOURCES = (ROOT / 'android/native/piano-auxos-efi.c', LIBMD_DIR / 'src/sha2.c',
           ROOT / 'vendor/zstd/zstddeclib.c', *(ZLIB_DIR / name for name in ZLIB))


def sha(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def build(output, arch, compiler=None, sysroot=None):
    output = output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    bundled = Path(os.environ.get('SUNUEFI_TOOLCHAIN_ROOT', ROOT / 'build/host-tools/usr'))
    env = os.environ.copy()
    if (bundled / 'bin').is_dir():
        env['PATH'] = str(bundled / 'bin') + os.pathsep + env.get('PATH', '')
        env['LD_LIBRARY_PATH'] = str(bundled / 'lib') + os.pathsep + env.get('LD_LIBRARY_PATH', '')
    cc = shutil.which(compiler or ('cc' if arch == 'host' else 'clang'), path=env['PATH'])
    if not cc:
        raise ValueError('Native compiler is unavailable')
    flags = ['-O2', '-std=c11', '-D_DEFAULT_SOURCE', '-Wall', '-Wextra', '-Werror',
             '-Wno-implicit-fallthrough',
             '-ffunction-sections', '-fdata-sections', '-Wl,--gc-sections',
             '-I' + str(LIBMD_DIR / 'include'), '-I' + str(ZLIB_DIR)]
    if arch == 'aarch64':
        flags += ['-static']
        if 'clang' in Path(cc).name:
            if not sysroot:
                raise ValueError('Cross clang requires an existing AArch64 libc/GCC --sysroot')
            flags += ['--target=aarch64-linux-gnu', '-fuse-ld=lld',
                      '--sysroot=' + str(Path(sysroot).resolve()),
                      '--gcc-toolchain=' + str(Path(sysroot).resolve() / 'usr')]
        elif sysroot:
            flags += ['--sysroot=' + str(Path(sysroot).resolve())]
    binary = output / 'piano-auxos-efi'
    subprocess.run([cc, *flags, *map(str, SOURCES), '-o', str(binary)], env=env, check=True)
    data = binary.read_bytes()
    if len(data) < 64 or data[:7] != b'\x7fELF\x02\x01\x01':
        raise ValueError('Unexpected native ELF format')
    static = True
    phoff = struct.unpack_from('<Q', data, 32)[0]
    phsize, phcount = struct.unpack_from('<HH', data, 54)
    for i in range(phcount):
        if struct.unpack_from('<I', data, phoff + i * phsize)[0] == 3:
            static = False
    if arch == 'aarch64' and (struct.unpack_from('<H', data, 18)[0] != 183 or not static):
        raise ValueError('AArch64 native tool must be a static ELF without PT_INTERP')
    record = {'arch': arch, 'compiler': cc,
              'compiler_version': subprocess.check_output([cc, '--version'], env=env, text=True).splitlines()[0],
              'compile_command': [cc, *flags, *map(str, SOURCES), '-o', str(binary)],
              'sources': {str(path.relative_to(ROOT)): sha(path) for path in SOURCES},
              'builder_sha256': sha(Path(__file__).resolve()),
              'executable': {'file': binary.name, 'bytes': binary.stat().st_size,
                             'sha256': sha(binary), 'static': static},
              'device_operation_performed': False}
    (output / 'manifest.json').write_text(json.dumps(record, indent=2) + '\n')
    return binary, record


def verify(binary, image, template, output):
    output.mkdir(parents=True, exist_ok=True)
    target = output / 'AuxOsBoot.efi'
    if target.exists():
        target.unlink()
    result = json.loads(subprocess.check_output([str(binary), 'generate', str(image),
                                                 str(template), str(target)], text=True))
    if not target.is_file() or target.stat().st_size != result['bytes']:
        raise ValueError('AuxOsBoot.efi size differs from its report')
    from build_auxos_efi import append_payload
    from package_auxos_boot import compact
    payload, packaging = compact(image)
    if packaging.get('direct_efi'):
        expected = payload
        layout = {'payload_offset': 0, 'payload_bytes': len(payload), 'image_bytes': len(payload)}
    else:
        expected, layout = append_payload(template.read_bytes(), payload)
    if target.read_bytes() != expected:
        raise ValueError('Native converter differs from the Python converter')
    result.update({'byte_equal_to_python': True, 'layout': layout,
                   'payload_sha256': result.get('payload_sha256', hashlib.sha256(payload).hexdigest())})
    (output / 'verify.json').write_text(json.dumps(result, indent=2) + '\n')
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--output', type=Path, default=ROOT / 'build/auxos-native')
    parser.add_argument('--arch', choices=('host', 'aarch64'), default='host')
    parser.add_argument('--cc')
    parser.add_argument('--sysroot', type=Path)
    parser.add_argument('--verify-image', type=Path)
    parser.add_argument('--verify-template', type=Path,
                        default=ROOT / 'artifacts/product/AuxOsBootTemplate.efi')
    args = parser.parse_args()
    binary, record = build(args.output, args.arch, args.cc, args.sysroot)
    if args.verify_image:
        record['verify'] = verify(binary, args.verify_image, args.verify_template,
                                  args.output.resolve())
        (args.output / 'manifest.json').write_text(json.dumps(record, indent=2) + '\n')
    print(json.dumps(record, indent=2))
