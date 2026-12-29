# SPDX-License-Identifier: GPL-3.0-or-later
# Adapted from projects/vidaa-stream/moonlight/build_client.py in jh1909/vidaaOS-moonlight.
"""Cross-build the real Moonlight control/transport core against TV system ABIs.

Link-only SDK stubs name the real system libraries. They must NEVER be
installed or executed: only the resulting client is transferred to the TV.
No vendor library contents are copied into the build or distribution.
"""
import argparse
import concurrent.futures
import hashlib
import json
import os
from pathlib import Path
import re
import struct
import subprocess

REPO = Path(__file__).resolve().parents[1]
HERE = REPO / "receiver"
PORT = REPO / "third_party/vidaaOS-moonlight/projects/vidaa-stream/moonlight"
PINNED = {
    'third_party/moonlight-embedded': 'f32e415aea6797d261d6b470dcf8bf18727341c2',
    'third_party/moonlight-embedded/third_party/moonlight-common-c': 'b126e481a195fdc7152d211def17190e3434bcce',
    'third_party/moonlight-embedded/third_party/moonlight-common-c/enet': 'dea6fb5414b180908b58c0293c831105b5d124dd',
    'third_party/openssl': 'e04bd3433fd84e1861bf258ea37928d9845e6a86',
    'third_party/FFmpeg': '7e0d640edf6c3eee1816b105c2f7498c4f948e74',
}


def check_inputs(zig):
    version = subprocess.check_output([str(zig.resolve()), 'version'], text=True).strip()
    if version != '0.14.1':
        raise ValueError(f'Expected Zig 0.14.1, got {version}')
    for name, expected in PINNED.items():
        folder = REPO / name
        actual = subprocess.check_output(['git', '-C', str(folder), 'rev-parse', 'HEAD'], text=True).strip()
        if actual != expected:
            raise ValueError(f'{name}: expected pinned revision {expected}, got {actual}')
        subprocess.run(['git', '-C', str(folder), 'diff', '--quiet', 'HEAD', '--', '.'], check=True)
    required = ['curl/curl.h', 'curl/curlver.h', 'expat.h', 'expat_external.h',
                'uuid/uuid.h', 'libavutil/avconfig.h', 'openssl/opensslconf.h']
    sdk = HERE / 'sdk/include'
    for name in required:
        if not (sdk / name).is_file():
            raise ValueError(f'Missing public SDK header: {name}')
    headers = sorted(sdk.rglob('*.h'))
    fingerprints = {p.relative_to(REPO).as_posix(): hashlib.sha256(p.read_bytes()).hexdigest() for p in headers}
    return {'zigVersion': version, 'sourceRevisions': PINNED, 'sdkHeaderSHA256': fingerprints}


def undefined_symbols(filename):
    data = filename.read_bytes()
    assert data[:6] == b"\x7fELF\x01\x01", "Expected ARM32 ELF object"
    offset = struct.unpack_from("<I", data, 32)[0]
    size, count = struct.unpack_from("<HH", data, 46)
    sections = [struct.unpack_from("<10I", data, offset + i * size) for i in range(count)]
    result = set()
    for section in sections:
        if section[1] not in (2, 11):
            continue
        strings = sections[section[6]]
        names = data[strings[4]:strings[4] + strings[5]]
        for p in range(section[4], section[4] + section[5], section[9]):
            name, _, _, info, _, index = struct.unpack_from("<IIIBBH", data, p)
            if not index and info >> 4 in (1, 2) and name:
                result.add(names[name:names.index(b"\0", name)].decode())
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zig", type=Path, default=REPO / ".tools/ziglang/zig")
    parser.add_argument("--interpreter", default="/lib/ld-linux-armhf.so.3")
    parser.add_argument('--check-inputs', action='store_true', help='Verify pinned sources/compiler/headers without compiling')
    args = parser.parse_args()
    inputs = check_inputs(args.zig)
    if args.check_inputs:
        print(json.dumps(inputs, indent=2))
        return
    upstream = REPO / "third_party/moonlight-embedded"
    common = upstream / "third_party/moonlight-common-c"
    sdk = HERE / "sdk/include"
    openssl = REPO / "third_party/openssl/include"
    ffmpeg = REPO / "third_party/FFmpeg"
    build = REPO / "build/receiver"
    build.mkdir(parents=True, exist_ok=True)
    assert re.fullmatch(r"/lib/[a-zA-Z0-9_.-]+", args.interpreter)
    env = dict(os.environ, ZIG_GLOBAL_CACHE_DIR=str(REPO / ".tools/zig-cache"), ZIG_LOCAL_CACHE_DIR=str(REPO / ".tools/zig-cache-local"))
    compiler = [str(args.zig.resolve()), "cc", "-target", "arm-linux-gnueabihf.2.31", "-mcpu=cortex_a7"]
    flags = ["-std=gnu11", "-O2", "-fPIC", "-ffunction-sections", "-fdata-sections", "-fstack-protector-strong", "-DNDEBUG", "-D_GNU_SOURCE", "-Wno-deprecated-declarations"]
    flags += ["-D" + name + "=1" for name in ["HAS_FCNTL", "HAS_IOCTL", "HAS_POLL", "HAS_GETADDRINFO", "HAS_GETNAMEINFO", "HAS_INET_PTON", "HAS_INET_NTOP", "HAS_MSGHDR_FLAGS", "HAS_SOCKLEN_T", "HAVE_CLOCK_GETTIME", "HAVE_CLOCK_MONOTONIC"]]
    includes = [sdk, sdk / "libavutil", openssl, ffmpeg, upstream / "libgamestream", common / "src", common / "enet/include", common / "reedsolomon", HERE, PORT]
    for folder in includes:
        flags += ["-I", str(folder)]
    sources = [upstream / "libgamestream" / (name + ".c") for name in ["client", "http", "mkcert", "xml"]]
    # Bound requests; disable proxy inheritance for this LAN-only frontend.
    http = sources[1].read_text(encoding="utf-8")
    needle = "curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);"
    assert needle in http
    http = http.replace(needle, needle + '\n  curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, 3000L);\n  curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 90000L);\n  curl_easy_setopt(curl, CURLOPT_PROXY, "");')
    # Bound host XML and artwork responses before reallocating memory.
    needle = "mem->memory = realloc(mem->memory, mem->size + realsize + 1);"
    assert needle in http
    http = http.replace(needle, "if (realsize > 2*1024*1024 || mem->size > 2*1024*1024 - realsize) return 0;\n  " + needle)
    (build / "http.c").write_text(http, encoding="utf-8")
    sources[1] = build / "http.c"
    sources += sorted((common / "src").glob("*.c")) + sorted((common / "reedsolomon").glob("*.c"))
    sources += [p for p in sorted((common / "enet").glob("*.c")) if p.name != "win32.c"]
    sources.append(HERE / "native_client.c")
    sources.append(PORT / "browser_mux.c")
    def compile_one(pair):
        i, source = pair
        target = build / f"part-{i:03}.o"
        command = compiler + flags + ["-c", str(source), "-o", str(target)]
        run = subprocess.run(command, env=env, capture_output=True, text=True)
        if run.returncode:
            raise RuntimeError(f"{source.name}:\n{run.stderr[-8000:]}")
        return target
    with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_one, enumerate(sources)))
    print(f"Compiled {len(objects)} real Moonlight/frontend objects", flush=True)
    groups = {
        "crypto.so.1.1": r"^(?:AES_|ASN1_|BIO_|BN_|CRYPTO_|ERR_|EVP_|OPENSSL_|OpenSSL_|PEM_|PKCS12_|RAND_|RSA_|SHA\d|X509_|i2d_|d2i_)",
        "curl.so.4": r"^curl_", "expat.so.1": r"^XML_", "uuid.so.1": r"^uuid_",
        "avcodec.so.58": r"^avcodec_|^av_codec_|^av_packet_", "avformat.so.58": r"^avformat_|^avio_|^av_write_", "avutil.so.56": r"^av_(?!codec|codec_|packet_|write_)", "swscale.so.5": r"^sws_|^swscale_",
    }
    symbols = set().union(*(undefined_symbols(p) for p in objects))
    libs = []
    for library, pattern in groups.items():
        names = sorted(s for s in symbols if re.search(pattern, s))
        if not names:
            continue
        stub = build / ("import-" + library + ".c")
        stub.write_text("/* LINK ONLY. NEVER DEPLOY. */\n" + "\n".join(f"void {s}(void){{}}" for s in names), encoding="ascii")
        exports = stub.with_suffix('.map')
        exports.write_text('{ global: ' + '; '.join(names) + '; local: *; };', encoding='ascii')
        output = build / ("lib" + library)
        subprocess.run(compiler + ["-shared", "-fPIC", str(stub), "-Wl,--version-script=" + str(exports), "-Wl,-soname,lib" + library, "-o", str(output)], env=env, check=True)
        libs.append(output)
    output = build / "moonlight-vidaa-arm"
    subprocess.run(compiler + [str(p) for p in objects] + ["-Wl,--gc-sections", "-Wl,-rpath,/usr/local/lib:/vendor/lib", "-Wl,--dynamic-linker=" + args.interpreter] + [str(p) for p in libs] + ["-lpthread", "-ldl", "-lm", "-s", "-o", str(output)], env=env, check=True)
    revision = subprocess.check_output(["git", "-C", str(upstream), "rev-parse", "HEAD"], text=True).strip()
    manifest = {"upstreamRevision": revision, "target": "ARM32 hard-float / glibc 2.31", "interpreter": args.interpreter, "sha256": hashlib.sha256(output.read_bytes()).hexdigest(), "systemLibraries": [p.name for p in libs], "size": output.stat().st_size, "deployedStubs": False, **inputs,
                'frontendSHA256': {p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in [HERE / 'native_client.c', PORT / 'browser_mux.c', PORT / 'browser_mux.h', PORT / 'mux_audio.inc', PORT / 'omx_info.inc', HERE / 'mouse_mode.h']}}
    (build / "manifest.json").write_text(json.dumps(manifest, indent=2), encoding="utf-8")
    print(json.dumps({key: manifest[key] for key in ['upstreamRevision', 'target', 'sha256', 'size', 'deployedStubs', 'zigVersion']}, indent=2))


if __name__ == "__main__":
    main()
