#!/usr/bin/env python3
"""Call the real opt-in XML entitlement provider in a booted XNU guest."""
import importlib.util
from pathlib import Path

spec = importlib.util.spec_from_file_location('runner', Path(__file__).with_name('xnu-trustcache-smoke.py'))
runner = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runner)

TEST = r'''
import gdb, json, struct, plistlib
def command(text):
    return gdb.execute(text, to_string=True)
def value(reg):
    return int(gdb.parse_and_eval('$'+reg)) & ((1<<64)-1)
def read(address, size):
    return bytes(gdb.selected_inferior().read_memory(address, size))
def write(address, data):
    gdb.selected_inferior().write_memory(address, data)
command('hbreak *'+hex(symbols['_load_init_program']))
command('continue')
assert value('pc') == symbols['_load_init_program']
assert read(symbols['_amfi'], 8) != bytes(8)
assert read(symbols['_img4if'], 8) == bytes(8)
return_site = value('x30')
command('delete breakpoints')
command('hbreak *'+hex(return_site))
saved = {r:value(r) for r in ['x'+str(i) for i in range(31)]+['sp','pc','cpsr']}
def call(name, *args):
    for reg, val in saved.items():
        command('set $%s = %#x' % (reg, val))
    for index, arg in enumerate(args):
        command('set $x%d = %#x' % (index, arg))
    command('set $x30 = %#x' % return_site)
    command('set $pc = %#x' % symbols['_'+name])
    command('continue')
    assert value('pc') == return_site, name
    return value('x0')
base = call('kern_os_malloc', 8192)
assert base
write(base, bytes(8192))
dictionary = {'test.true':True, 'test.false':False, 'test.string':'hello', 'test.array':['one','two']}
xml = plistlib.dumps(dictionary)
blob = struct.pack('>II', 0xfade7171, len(xml)+8)+xml
write(base, blob)
ent = call('yukino_entitlements_create', base, len(blob))
assert ent
assert call('yukino_entitlements_count', ent) == 4
def string(text):
    write(base+2048, text.encode()+b'\0')
    return base+2048
for key, expected in [('test.true',1),('test.false',0),('test.string',0),('absent',0)]:
    assert call('yukino_entitlements_bool', ent, string(key)) == expected
assert call('yukino_entitlements_bool', ent, 0) == 0
write(base+3072, b'hello\0')
assert call('yukino_entitlements_string', ent, string('test.string'), base+3072) == 1
write(base+3072, b'two\0')
assert call('yukino_entitlements_string', ent, string('test.array'), base+3072) == 1
assert call('yukino_entitlements_string', ent, string('test.string'), base+3072) == 0
assert call('yukino_entitlements_string', ent, 0, base+3072) == 0
copied = call('yukino_entitlements_copy_dict', ent)
assert copied
call('osobject_release', copied)
copied = call('yukino_entitlements_copy_object', ent, string('test.array'))
assert copied
call('osobject_release', copied)
assert call('yukino_entitlements_copy_object', ent, string('absent')) == 0
assert call('yukino_entitlements_copy_xml', ent, base+4096) == 1
copied = struct.unpack('<Q', read(base+4096, 8))[0]
assert read(copied, len(blob)) == blob
call('kfree_data_external', copied, len(blob))
assert call('yukino_entitlements_copy_xml', ent, 0) == 0
call('osobject_release', ent)
for data, length in [(b'badmagic'+xml, len(blob)), (blob, 7), (blob, 65537),
                     (struct.pack('>II',0xfade7171,14)+b'<bad/>',14)]:
    write(base, data)
    assert call('yukino_entitlements_create', base, length) == 0
call('kern_os_free', base)
for reg, val in saved.items():
    command('set $%s = %#x' % (reg, val))
with open(report_path, 'w') as stream:
    json.dump({'passed':True, 'real_kernel_calls':True, 'xml_bool_string_array_queries':True,
               'missing_and_wrong_type_denied':True, 'malformed_and_oversized_blobs_denied':True,
               'retained_objects_and_xml_copy_verified':True, 'image4_available':False,
               'hardware_tested':False, 'apple_launchd_started':False}, stream, indent=2)
command('detach')
'''

SYMBOLS = {'_load_init_program', '_osobject_release', '_kfree_data_external'}
SYMBOLS.update('_yukino_entitlements_'+name for name in (
    'create', 'count', 'bool', 'string', 'copy_dict', 'copy_object', 'copy_xml'))

if __name__ == '__main__':
    runner.main(TEST, SYMBOLS, 'Native XML entitlement queries, denials and object lifetimes verified')
