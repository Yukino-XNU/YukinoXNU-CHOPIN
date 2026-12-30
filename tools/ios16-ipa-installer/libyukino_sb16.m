#import <Foundation/Foundation.h>
#import <objc/runtime.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* FBSApplicationTrustStateTrusted = 8 on iOS 16 */
static unsigned long long
yukino_hook_trust_state(id self, SEL _cmd, id appInfo)
{
	(void)self; (void)_cmd; (void)appInfo;
	return 8ULL;
}

static void
yukino_install_sb_hooks(void)
{
	const char *classes[] = {
		"FBSSignatureValidationService",
		"FBSApplicationTrustFacade",
		"FBSApplicationTrustDataProvider",
	};
	const char *sels[] = {
		"trustStateForApplication:",
		"_validateApp:",
	};
	for (size_t i = 0; i < sizeof(classes) / sizeof(classes[0]); i++) {
		Class cls = objc_getClass(classes[i]);
		if (cls == Nil) continue;
		for (size_t j = 0; j < sizeof(sels) / sizeof(sels[0]); j++) {
			Method m = class_getInstanceMethod(cls, sel_registerName(sels[j]));
			if (m != NULL) {
				method_setImplementation(m, (IMP)yukino_hook_trust_state);
			}
		}
	}
}

__attribute__((constructor))
static void
yukino_sb16_init(void)
{
	const char *pn = getprogname();
	if (pn == NULL || strcmp(pn, "SpringBoard") != 0) {
		return;
	}
	yukino_install_sb_hooks();
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 1LL * NSEC_PER_SEC),
	    dispatch_get_main_queue(), ^{
		yukino_install_sb_hooks();
	});
}
