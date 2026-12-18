/* The experimental allocator fallback must retain real pointer type checks. */
#include "../linux/compiler-compat.h"

struct first { int value; };
struct second { int value; };
typedef struct first first_type;
typedef struct second second_type;

_Static_assert(__builtin_xnu_types_compatible(first_type, first_type), "same type");
_Static_assert(!__builtin_xnu_types_compatible(first_type, second_type), "distinct structures");
_Static_assert(__builtin_xnu_types_compatible(YUKINO_POINTEE((void *)0), void), "void pointer");
_Static_assert(__builtin_xnu_types_compatible(YUKINO_POINTEE((first_type *)0), first_type), "typed pointer");
_Static_assert(__builtin_xnu_type_summary(first_type) == (1UL << 3), "unknown layout is mixed");
_Static_assert(sizeof(__builtin_xnu_type_signature(first_type)) > 1, "mixed signatures cannot be empty");
_Static_assert(__builtin_xnu_type_summary(int) == (1UL << 2), "arithmetic is data");
_Static_assert(__builtin_xnu_type_summary(void *) == (1UL << 3), "pointers are never data-only");
#ifdef __cplusplus
_Static_assert(__builtin_xnu_type_summary(unsigned char[16]) == (1UL << 2), "byte arrays are data");
#endif

#ifdef YUKINO_EXPECT_TYPE_MISMATCH
_Static_assert(__builtin_xnu_types_compatible(first_type, second_type), "must reject mismatched types");
#endif
