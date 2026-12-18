#pragma once

/* Experimental XNU bootstrap only. These do not register corecrypto or claim
 * that digest/cipher services are available. Kmem keeps its
 * stateless hardware source for the lifetime of its contexts. */
void yukino_random_require(void *output, __SIZE_TYPE__ size);
void yukino_random_uniform(__UINT64_TYPE__ bound, __UINT64_TYPE__ *value);
void yukino_random_bootstrap(void);
void yukino_random_init(void);
