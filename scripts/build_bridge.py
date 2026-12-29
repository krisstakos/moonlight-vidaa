# SPDX-License-Identifier: GPL-3.0-or-later
# Adapted from projects/vidaa-stream/moonlight/build_rtc.py in jh1909/vidaaOS-moonlight.
"""Build pinned libdatachannel for ARM32; no vendor binaries are copied."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import re
import struct
import shutil
from build_receiver import undefined_symbols

REPO = Path(__file__).resolve().parents[1]
HERE = REPO / "bridge"
PORT = REPO / "third_party/vidaaOS-moonlight/projects/vidaa-stream/moonlight"
REVISION = '6b1e2e620f1e37f0eafeee702eaea0043cb305fd'
PINNED = {'': REVISION,
          'deps/json': '55f93686c01528224f448c19128836e7df245f72',
          'deps/libjuice': 'b89c792e3612faf2f12cf35bcc56857313a06be3',
          'deps/libsrtp': '24b3bf8f19b6f5ab4cd2bcceb4f4064efca86fd5',
          'deps/plog': '94899e0b926ac1b0f4750bfbd495167b4a6ae9ef',
          'deps/usrsctp': 'fec583d54493f879d2ae44a743423bf8a04371ab'}


def needed_libraries(binary):
    data = binary.read_bytes()
    offset = struct.unpack_from('<I', data, 32)[0]
    size, count = struct.unpack_from('<HH', data, 46)
    sections = [struct.unpack_from('<10I', data, offset+i*size) for i in range(count)]
    for section in sections:
        if section[1] == 6:
            strings = sections[section[6]]
            names = data[strings[4]:strings[4]+strings[5]]
            return [names[value:names.index(b'\0', value)].decode() for at in range(section[4], section[4]+section[5], 8)
                    for tag, value in [struct.unpack_from('<II', data, at)] if tag == 1]
    raise ValueError('Missing ELF dynamic dependencies')


def archive_symbols(archive, folder):
    data = archive.read_bytes()
    if data[:8] != b'!<arch>\n':
        raise ValueError('Expected normal static archive')
    at, symbols, index = 8, set(), 0
    while at + 60 <= len(data):
        size = int(data[at+48:at+58].strip())
        payload = data[at+60:at+60+size]
        if payload[:6] == b'\x7fELF\x01\x01':
            obj = folder / f'{archive.stem}-{index}.o'
            obj.write_bytes(payload)
            symbols.update(undefined_symbols(obj)); index += 1
        at += 60 + size + (size & 1)
    return symbols


def link_helper(zig, source, build, env, target):
    folder = REPO / 'build/bridge'
    folder.mkdir(parents=True, exist_ok=True)
    obj = folder / 'rtc_bridge.o'
    compile_flags = [str(zig), 'c++', *target, '-std=c++17', '-O2', '-DNDEBUG', '-fPIC', '-ffunction-sections', '-fdata-sections',
                    '-DRTC_STATIC=1', '-DRTC_ENABLE_MEDIA=1', '-DRTC_ENABLE_WEBSOCKET=0',
                    '-I', str(source / 'include'), '-I', str(source / 'include/rtc'), '-I', str(source / 'deps/json/include'),
                    '-I', str(source / 'src'), '-I', str(source / 'deps/plog/include'),
                    '-I', str(PORT), '-I', str(REPO / 'receiver/sdk/include'), '-I', str(REPO / 'third_party/openssl/include')]
    subprocess.run(compile_flags + ['-c', str(HERE / 'rtc_bridge.cpp'), '-o', str(obj)], env=env, check=True)
    pacer_obj = folder / 'rtc_pacer_api.o'
    subprocess.run(compile_flags + ['-c', str(HERE / 'rtc_pacer_api.cpp'), '-o', str(pacer_obj)], env=env, check=True)
    archives = [build / 'libdatachannel-static.a', build / 'deps/usrsctp/usrsctplib/libusrsctp.a',
                build / 'deps/libsrtp/libsrtp2.a', build / 'deps/libjuice/libjuice-static.a']
    symbols = undefined_symbols(obj) | undefined_symbols(pacer_obj)
    for archive in archives:
        symbols.update(archive_symbols(archive, folder))
    groups = {
        'ssl.so.1.1': r'^(?:SSL_|TLS_|DTLS_|OPENSSL_init_ssl)',
        'crypto.so.1.1': r'^(?:AES_|ASN1_|BIO_|BN_|CRYPTO_|ERR_|EVP_|OPENSSL_|OpenSSL_|PEM_|PKCS|RAND_|RSA_|SHA\d|X509|i2d_|d2i_|HMAC_|EC_|ECDSA_|OBJ_|GENERAL_|DH_|DSA_)',
        # This explicit SONAME preserves libm even when the cross driver's -lm
        # handling would leave math references to a transitive libc dependency.
        'm.so.6': r'^(?:ceil|ceilf|floor|floorf|round|roundf|trunc|truncf|sqrt|sqrtf|pow|powf|log|logf|exp|expf)$',
    }
    libraries = []
    assigned = set()
    for name, pattern in groups.items():
        names = sorted(s for s in symbols - assigned if re.search(pattern, s))
        assigned.update(names)
        stub = folder / ('import-' + name + '.c')
        stub.write_text('/* LINK ONLY. NEVER DEPLOY. */\n' + '\n'.join(f'void {s}(void){{}}' for s in names), encoding='ascii')
        exports = folder / ('import-' + name + '.exports')
        exports.write_text('{ global: ' + ' '.join(s + ';' for s in names) + ' local: *; };\n', encoding='ascii')
        library = folder / ('libvidaa-math-import.so' if name == 'm.so.6' else 'lib' + name)
        subprocess.run([str(zig), 'cc', *target, '-shared', '-fPIC', '-fno-builtin', str(stub), '-Wl,-soname,lib' + name,
                        '-Wl,--version-script=' + str(exports), '-o', str(library)], env=env, check=True)
        libraries.append(library)
    binary = folder / 'vidaa-rtc-bridge-arm'
    subprocess.run([str(zig), 'c++', *target, str(obj), str(pacer_obj), '-Wl,--start-group', *map(str, archives), '-Wl,--end-group',
                    *map(str, libraries), '-Wl,--gc-sections', '-Wl,-rpath,/usr/local/lib:/vendor/lib',
                    '-Wl,--dynamic-linker=/lib/ld-linux-armhf.so.3', '-lpthread', '-ldl', '-Wl,--no-as-needed', '-lm', '-Wl,--as-needed', '-s', '-o', str(binary)], env=env, check=True)
    manifest = {'revision': REVISION, 'target': 'arm-linux-gnueabihf.2.31', 'sha256': hashlib.sha256(binary.read_bytes()).hexdigest(),
                'sourceRevisions': PINNED,
                'size': binary.stat().st_size, 'deployedStubs': False,
                'systemLibraries': needed_libraries(binary),
                'linkStubExportPolicy': 'explicit-only',
                'sourceSHA256': hashlib.sha256((HERE / 'rtc_bridge.cpp').read_bytes()).hexdigest()}
    manifest['pacerSourceSHA256'] = hashlib.sha256((HERE / 'rtc_pacer_api.cpp').read_bytes()).hexdigest()
    manifest['pacerHeaderSHA256'] = hashlib.sha256((PORT / 'rtc_pacer.hpp').read_bytes()).hexdigest()
    unresolved_math = undefined_symbols(binary) & {'ceil', 'ceilf', 'floor', 'floorf', 'round', 'roundf', 'sqrt', 'sqrtf'}
    if unresolved_math and 'libm.so.6' not in manifest['systemLibraries']:
        raise ValueError('Math imports must resolve from libm or the linked compiler runtime')
    manifest['mathLinkage'] = 'system-libm' if 'libm.so.6' in manifest['systemLibraries'] else 'linked-compiler-runtime'
    (folder / 'manifest.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
    print(json.dumps(manifest, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--configure-only', action='store_true')
    parser.add_argument('--helper-only', action='store_true', help='Link the helper using the already built pinned libraries')
    parser.add_argument('--check-inputs', action='store_true', help='Verify source pins and tools without building')
    parser.add_argument('--zig', type=Path, default=REPO / '.tools/ziglang/zig')
    parser.add_argument('--cmake', type=Path, default=Path(shutil.which('cmake') or 'cmake'))
    parser.add_argument('--ninja', type=Path, default=Path(shutil.which('ninja') or 'ninja'))
    args = parser.parse_args()
    source = REPO / 'third_party/libdatachannel'
    for name, expected in PINNED.items():
        folder = source / name
        actual = subprocess.check_output(['git', '-C', str(folder), 'rev-parse', 'HEAD'], text=True).strip()
        if actual != expected:
            raise ValueError(f'Unexpected source revision: libdatachannel/{name}')
        subprocess.run(['git', '-C', str(folder), 'diff', '--quiet', '--ignore-submodules=all', 'HEAD', '--', '.'], check=True)
    zig, cmake, ninja = args.zig.resolve(), args.cmake.resolve(), args.ninja.resolve()
    if subprocess.check_output([str(zig), 'version'], text=True).strip() != '0.14.1':
        raise ValueError('Expected Zig 0.14.1')
    if args.check_inputs:
        print(json.dumps({'sourceRevisions': PINNED, 'zig': str(zig), 'cmake': str(cmake), 'ninja': str(ninja)}, indent=2))
        return
    build = REPO / 'build/libdatachannel'
    build.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(REPO / '.tools/zig-cache'),
               ZIG_LOCAL_CACHE_DIR=str(REPO / '.tools/zig-cache-local'))
    target = ['-target', 'arm-linux-gnueabihf.2.31', '-mcpu=cortex_a7']
    if args.helper_only:
        link_helper(zig, source, build, env, target)
        return
    # Link-only placeholders for CMake's OpenSSL discovery. Never deploy these.
    stub = build / 'openssl-import.c'
    stub.write_text('void SSL_CTX_new(void){}\nvoid SSL_new(void){}\n', encoding='ascii')
    ssl = build / 'libssl.so.1.1'
    subprocess.run([str(zig), 'cc', *target, '-shared', '-fPIC', str(stub),
                    '-Wl,-soname,libssl.so.1.1', '-o', str(ssl)], env=env, check=True)
    crypto = REPO / 'build/receiver/libcrypto.so.1.1'
    toolchain = build / 'vidaa-arm.cmake'
    z = zig.as_posix()
    compiler = ';'.join([z, 'cc', *target])
    cxx = ';'.join([z, 'c++', *target])
    toolchain.write_text('\n'.join([
        'set(CMAKE_SYSTEM_NAME Linux)', 'set(CMAKE_SYSTEM_PROCESSOR arm)',
        f'set(CMAKE_C_COMPILER "{compiler}")', f'set(CMAKE_CXX_COMPILER "{cxx}")',
        'set(CMAKE_TRY_COMPILE_TARGET_TYPE STATIC_LIBRARY)', f'set(CMAKE_AR "{z}")',
        'set(CMAKE_C_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <LINK_FLAGS> <OBJECTS>")',
        'set(CMAKE_CXX_ARCHIVE_CREATE "<CMAKE_AR> ar qc <TARGET> <LINK_FLAGS> <OBJECTS>")',
        'set(CMAKE_C_ARCHIVE_APPEND "<CMAKE_AR> ar q <TARGET> <LINK_FLAGS> <OBJECTS>")',
        'set(CMAKE_CXX_ARCHIVE_APPEND "<CMAKE_AR> ar q <TARGET> <LINK_FLAGS> <OBJECTS>")',
        'set(CMAKE_C_ARCHIVE_FINISH "")', 'set(CMAKE_CXX_ARCHIVE_FINISH "")',
    ]) + '\n', encoding='utf-8')
    command = [str(cmake), '-S', str(source), '-B', str(build), '-G', 'Ninja',
               '-DCMAKE_TOOLCHAIN_FILE=' + str(toolchain), '-DCMAKE_MAKE_PROGRAM=' + str(ninja),
               '-DCMAKE_BUILD_TYPE=Release', '-DBUILD_SHARED_LIBS=OFF', '-DNO_WEBSOCKET=ON',
               '-DNO_EXAMPLES=ON', '-DNO_TESTS=ON', '-DNO_MEDIA=OFF',
               '-DOPENSSL_INCLUDE_DIR=' + str(REPO / 'third_party/openssl/include'),
               '-DOPENSSL_SSL_LIBRARY=' + str(ssl), '-DOPENSSL_CRYPTO_LIBRARY=' + str(crypto),
               '-DCMAKE_C_FLAGS_RELEASE=-I' + str(REPO / 'receiver/sdk/include') + ' -O2 -DNDEBUG -ffunction-sections -fdata-sections',
               '-DCMAKE_CXX_FLAGS_RELEASE=-I' + str(REPO / 'receiver/sdk/include') + ' -O2 -DNDEBUG -ffunction-sections -fdata-sections']
    subprocess.run(command, env=env, check=True)
    if not args.configure_only:
        subprocess.run([str(cmake), '--build', str(build), '--target', 'datachannel-static', '--parallel', '4'], env=env, check=True)
        link_helper(zig, source, build, env, target)
    print(json.dumps({'revision': REVISION, 'build': str(build), 'target': 'arm-linux-gnueabihf.2.31', 'deployedStubs': False}))


if __name__ == '__main__':
    main()
