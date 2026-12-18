#!/usr/bin/env python3
"""Call real XNU trust-cache APIs under QEMU/GDB with providers absent."""
import argparse
import json
import os
from pathlib import Path
import select
import shutil
import socket
import subprocess
import time


GUEST_TEST = r'''
import gdb, json, struct, hashlib
def command(text):
    return gdb.execute(text, to_string=True)
def value(reg):
    return int(gdb.parse_and_eval('$' + reg)) & ((1 << 64)-1)
def read(addr, size):
    return bytes(gdb.selected_inferior().read_memory(addr, size))
def write(addr, data):
    gdb.selected_inferior().write_memory(addr, data)
command('hbreak *' + hex(symbols['_trust_cache_runtime_init']))
command('continue')
assert value('pc') == symbols['_trust_cache_runtime_init'], ('entry', value('pc'))
return_site = value('x30')
command('delete breakpoints')
command('hbreak *' + hex(return_site))
command('continue')
assert value('pc') == return_site, ('return', value('pc'), return_site)
for name in ('_img4if', '_amfi', '_trust_cache_rt', '_trust_cache_mut_rt'):
    assert read(symbols[name], 8) == bytes(8), name
saved = {r: value(r) for r in ['x'+str(n) for n in range(31)] + ['sp', 'pc', 'cpsr']}
def call(name, *args):
    for reg, val in saved.items():
        command('set $%s = %#x' % (reg, val))
    for n, arg in enumerate(args):
        command('set $x%d = %#x' % (n, arg & ((1 << 64)-1)))
    command('set $x30 = %#x' % return_site)
    command('set $pc = %#x' % symbols['_' + name])
    command('continue')
    assert value('pc') == return_site, name
    return value('x0') & 0xffffffff
def pointer_call(name, *args):
    call(name, *args)
    return value('x0')
buffer = pointer_call('kern_os_malloc', 512)
assert buffer != 0, ('allocator returned NULL', value('x0'), value('pc'))
write(buffer, b'\xa5' * 512)
checks = []
def expect(name, expected, *args):
    actual = call(name, *args)
    assert actual == expected, (name, actual, expected, args)
    checks.append({'api': name, 'arguments': list(args), 'result': actual})
NOT_FOUND, NOT_SUPPORTED, INVALID = 56, 46, 4
for query_type in (0, 1, 2):
    expect('query_trust_cache', NOT_FOUND, query_type, buffer, buffer+64)
expect('query_trust_cache', NOT_FOUND, 0, buffer, 0)
expect('query_trust_cache', INVALID, 3, buffer, buffer+64)
expect('query_trust_cache', INVALID, 0xffffffff, buffer, buffer+64)
expect('query_trust_cache', INVALID, 0, 0, buffer+64)
expect('check_trust_cache_runtime_for_uuid', NOT_FOUND, buffer)
expect('check_trust_cache_runtime_for_uuid', INVALID, 0)
expect('load_trust_cache_with_type', NOT_SUPPORTED, 4, buffer, 1, 0, 0, 0, 0)
expect('load_trust_cache_with_type', NOT_SUPPORTED, 4, buffer, 1, buffer+16, 1, 0, 0)
for kind in (0, 1, 2, 25, 255, 0xffffffff):
    expect('load_trust_cache_with_type', INVALID, kind, buffer, 1, 0, 0, 0, 0)
expect('load_trust_cache_with_type', INVALID, 4, 0, 1, 0, 0, 0, 0)
expect('load_trust_cache_with_type', INVALID, 4, buffer, 0, 0, 0, 0, 0)
expect('load_trust_cache_with_type', INVALID, 4, buffer, 1, 0, 1, 0, 0)
expect('load_trust_cache_with_type', INVALID, 4, buffer, 1, 0, 0, 0, 1)
expect('load_trust_cache', NOT_SUPPORTED, buffer, 1, 0, 0)
expect('load_trust_cache', INVALID, 0, 1, 0, 0)
expect('load_legacy_trust_cache', NOT_SUPPORTED, buffer, 1)
expect('load_legacy_trust_cache', INVALID, 0, 1)
expect('load_legacy_trust_cache', INVALID, buffer, 0)
assert read(buffer, 512) == b'\xa5' * 512
expect('static_trust_cache_capabilities', NOT_SUPPORTED, buffer+16, buffer+32, buffer+48)
expected = bytearray(b'\xa5' * 512)
for offset, length in ((16, 4), (32, 8), (48, 8)):
    expected[offset:offset+length] = bytes(length)
assert read(buffer, 512) == expected
call('load_static_trust_cache')
crypto_checks = []
if crypto:
    assert read(symbols['_g_crypto_funcs'], 8) == bytes(8)
    scratch = pointer_call('kern_os_malloc', 4096)
    assert scratch != 0
    write(scratch, bytes(4096))
    key, plain, cipher, restored, iv = [scratch+i for i in (1024, 1088, 1152, 1216, 1280)]
    vectors = (
        ('000102030405060708090a0b0c0d0e0f', '69c4e0d86a7b0430d8cdb78070b4c55a'),
        ('000102030405060708090a0b0c0d0e0f1011121314151617', 'dda97ca4864cdfe06eaf70a0ec0d7191'),
        ('000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f', '8ea2b7ca516745bfeafc49904b496089'))
    original = bytes.fromhex('00112233445566778899aabbccddeeff')
    for key_hex, ciphertext in vectors:
        raw_key = bytes.fromhex(key_hex)
        write(key, raw_key); write(plain, original)
        assert call('aes_encrypt_key', key, len(raw_key), scratch) == 0
        assert call('aes_decrypt_key', key, len(raw_key), scratch+512) == 0
        assert call('aes_encrypt', plain, cipher, scratch) == 0
        assert read(cipher, 16) == bytes.fromhex(ciphertext)
        assert call('aes_decrypt', cipher, restored, scratch+512) == 0
        assert read(restored, 16) == original
        assert read(plain, 16) == original
        crypto_checks.append('NIST AES-%d ECB encrypt/decrypt' % (len(raw_key)*8))
    raw_key = bytes.fromhex('2b7e151628aed2a6abf7158809cf4f3c')
    original = bytes.fromhex('6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51')
    expected_cipher = bytes.fromhex('7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2')
    raw_iv = bytes(range(16))
    write(key, raw_key); write(plain, original); write(iv, raw_iv)
    assert call('aes_encrypt_key', key, 16, scratch) == 0
    assert call('aes_decrypt_key', key, 16, scratch+512) == 0
    assert call('aes_encrypt_cbc', plain, iv, 2, cipher, scratch) == 0
    assert read(cipher, 32) == expected_cipher and read(iv, 16) == raw_iv
    assert call('aes_decrypt_cbc', cipher, iv, 2, cipher, scratch+512) == 0
    assert read(cipher, 32) == original
    crypto_checks.append('NIST AES-128 CBC two blocks and in-place decrypt')
    for invalid_length in (0, 15, 17, 33):
        assert call('aes_encrypt_key', key, invalid_length, scratch) != 0
    assert call('aes_encrypt_key', 0, 16, scratch) != 0
    crypto_checks.append('invalid AES keys refused')
    for message, expected_hash in (
            (b'', 'e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855'),
            (b'abc', 'ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad')):
        write(plain, message)
        call('SHA256_Init', scratch)
        call('SHA256_Update', scratch, plain, len(message))
        call('SHA256_Final', cipher, scratch)
        assert read(cipher, 32) == bytes.fromhex(expected_hash)
        crypto_checks.append('SHA-256 known answer length=%d' % len(message))
    # Exercise the actual legacy kernel APIs, including streaming across blocks.
    for kind, prefix, size in (('md5', 'MD5', 16), ('sha1', 'SHA1', 20),
                               ('sha384', 'SHA384_', 48), ('sha512', 'SHA512_', 64)):
        for message in (b'', b'abc', b'abc123' * 83):
            write(plain, message)
            call(prefix+'Init', scratch)
            for offset in range(0, len(message), 17):
                call(prefix+'Update', scratch, plain+offset, min(17, len(message)-offset))
            call(prefix+'Final', restored, scratch)
            assert read(restored, size) == hashlib.new(kind, message).digest(), (kind, len(message))
            crypto_checks.append('%s streaming known answer length=%d' % (kind, len(message)))
    call('kern_os_free', scratch)
call('kern_os_free', buffer)
for reg, val in saved.items():
    command('set $%s = %#x' % (reg, val))
with open(report_path, 'w') as stream:
    json.dump({'passed': True, 'real_kernel_calls': checks,
               'providers_registered': False, 'runtime_pointers_null': True,
               'input_and_output_canaries_intact': True, 'trust_granted': False,
               'hardware_tested': False, 'crypto_known_answers': crypto_checks}, stream, indent=2)
command('detach')
'''


def main(guest_test=GUEST_TEST, extra_symbols=(), success_message='Real XNU trust-cache APIs reject unavailable services; input/output canaries intact'):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('image', type=Path)
    parser.add_argument('--firmware', type=Path, required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--gdb', type=Path)
    parser.add_argument('--crypto', action='store_true', help='also exercise native SHA-256 and AES known answers')
    args = parser.parse_args()
    root = Path(__file__).resolve().parent.parent
    gdb = args.gdb or shutil.which('gdb-multiarch') or root/'build/tools/gdb/usr/bin/gdb-multiarch'
    if not Path(gdb).is_file():
        parser.error('gdb-multiarch is required; install it or pass --gdb')
    qemu = root/'build/tools/llvm/usr/bin/qemu-system-aarch64'
    env = os.environ.copy()
    env['LD_LIBRARY_PATH'] = str(qemu.parent.parent/'lib/x86_64-linux-gnu') + ':' + env.get('LD_LIBRARY_PATH', '')
    nm = root/'build/tools/llvm/usr/lib/llvm-18/bin/llvm-nm'
    listing = subprocess.check_output([str(nm), str(root/'out/xnu/linux/kernel')], text=True)
    symbols = {p[2]: int(p[0], 16) for line in listing.splitlines() if len(p := line.split()) == 3}
    wanted = {'_trust_cache_runtime_init', '_img4if', '_amfi', '_trust_cache_rt', '_trust_cache_mut_rt',
              '_kern_os_malloc', '_kern_os_free', '_query_trust_cache', '_check_trust_cache_runtime_for_uuid',
              '_load_trust_cache_with_type', '_load_trust_cache', '_load_legacy_trust_cache',
              '_static_trust_cache_capabilities', '_load_static_trust_cache'}
    wanted.update(extra_symbols)
    if args.crypto:
        wanted.update('_' + name for name in ('g_crypto_funcs', 'aes_encrypt_key', 'aes_decrypt_key',
                      'aes_encrypt', 'aes_decrypt', 'aes_encrypt_cbc', 'aes_decrypt_cbc',
                      'SHA256_Init', 'SHA256_Update', 'SHA256_Final',
                      'MD5Init', 'MD5Update', 'MD5Final', 'SHA1Init', 'SHA1Update', 'SHA1Final',
                      'SHA384_Init', 'SHA384_Update', 'SHA384_Final', 'SHA512_Init', 'SHA512_Update', 'SHA512_Final'))
    symbols = {name: symbols[name] for name in wanted}
    kernel = (root/'out/xnu/linux/kernel').read_bytes()
    if args.image.read_bytes().count(kernel) != 1:
        raise ValueError('test Image must embed the exact current kernel')
    args.output.mkdir(parents=True, exist_ok=True)
    report = args.output.resolve()/'validation.json'
    report.write_text(json.dumps({'passed': False, 'hardware_tested': False})+'\n')
    with socket.socket() as address:
        address.bind(('127.0.0.1', 0)); port = address.getsockname()[1]
    command = [str(qemu), '-machine', 'virt,gic-version=3,virtualization=on,secure=on',
               '-cpu', 'max', '-m', '512M', '-smp', '1', '-display', 'none', '-monitor', 'none',
               '-serial', 'stdio', '-nic', 'none', '-no-reboot', '-bios', str(args.firmware.resolve()),
               '-device', f'loader,file={args.image.resolve()},addr=0x40200000,force-raw=on',
               '-S', '-gdb', f'tcp:127.0.0.1:{port}']
    script = args.output.resolve()/'api.gdb'
    script.write_text('set pagination off\nset confirm off\nset auto-load off\nset architecture aarch64\n'
                      f'target remote 127.0.0.1:{port}\npython\nsymbols={symbols!r}\n'
                      f'report_path={str(report)!r}\ncrypto={args.crypto!r}\n' + guest_test + '\nend\nquit\n')
    output = bytearray()
    with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT, env=env) as proc:
        try:
            # QEMU's GDB socket is ready before resuming this stopped guest.
            deadline = time.monotonic()+5
            while True:
                try:
                    with socket.create_connection(('127.0.0.1', port), timeout=.1):
                        break
                except OSError:
                    if time.monotonic() >= deadline:
                        raise ValueError('GDB server did not start')
                    time.sleep(.05)
            with (args.output/'gdb.log').open('wb') as log:
                with subprocess.Popen([str(gdb), '-nx', '-nh', '-batch', '-x', str(script)],
                                      stdout=log, stderr=subprocess.STDOUT) as debugger:
                    try:
                        deadline = time.monotonic()+30
                        sent = False
                        while debugger.poll() is None:
                            if time.monotonic() >= deadline:
                                raise ValueError('guest API calls timed out; see gdb.log')
                            if select.select([proc.stdout], [], [], .1)[0]:
                                output.extend(os.read(proc.stdout.fileno(), 4096))
                            if not sent and b'Volume +/-: select | Power: boot\r\n' in output:
                                proc.stdin.write(b'\r'); proc.stdin.flush(); sent = True
                        if debugger.returncode or not json.loads(report.read_text())['passed']:
                            raise ValueError('guest API assertions failed; see gdb.log')
                    finally:
                        debugger.terminate()
                        try:
                            debugger.wait(timeout=3)
                        except subprocess.TimeoutExpired:
                            debugger.kill(); debugger.wait(timeout=3)
        finally:
            proc.terminate()
            try:
                tail, _ = proc.communicate(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill(); tail, _ = proc.communicate()
            output.extend(tail)
            (args.output/'kernel.log').write_bytes(output)
    print(success_message)


if __name__ == '__main__':
    main()
