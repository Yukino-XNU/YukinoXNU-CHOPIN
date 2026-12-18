"""The current, explicitly tested standalone-XNU dependency boundary."""
STOP_MARKER = b'YukinoXNU: XNU SMP online=1/1'
STOP_REASON = 'native platform, SGI, scheduler and SMP online; RAM-root PID 1 tested separately'
TRUST_CACHE_UNAVAILABLE = b'trust-cache service unavailable: Image4=missing AMFI=missing'
MAC_INITIALIZED = b'MAC Framework successfully initialized'


def validate_boundary(output):
    for marker in (STOP_MARKER, b'ADT platform registered', TRUST_CACHE_UNAVAILABLE, MAC_INITIALIZED):
        if marker not in output:
            raise ValueError(f'expected XNU checkpoint missing: {marker!r}')
    if b'image4 interface not available' in output or b'amfi interface not available' in output:
        raise ValueError('missing-provider startup panic regressed')
