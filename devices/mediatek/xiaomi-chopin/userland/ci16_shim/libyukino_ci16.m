#import <Foundation/Foundation.h>
#import <CoreImage/CoreImage.h>
#import <objc/runtime.h>
#include <fcntl.h>
#include <mach-o/dyld.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static _Thread_local int g_ci16_in_hook = 0;
static atomic_int g_skview_done = 0;

static id (*g_orig_initWithOptions)(id, SEL, NSDictionary *) = NULL;
static id (*g_orig_contextWithOptions)(id, SEL, NSDictionary *) = NULL;
static id (*g_orig_contextWithEAGL)(id, SEL, id) = NULL;
static id (*g_orig_contextWithEAGLOpts)(id, SEL, id, NSDictionary *) = NULL;
static id (*g_orig_internalWithEAGLOpts)(id, SEL, id, NSDictionary *) = NULL;

static void
ci16_log(const char *fmt, ...)
{
	static int log_cnt = 0;
	if (log_cnt >= 32) return;
	log_cnt++;

	char msg[512];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(msg, sizeof(msg), fmt, ap);
	va_end(ap);
	if (n <= 0) return;

	NSString *tmpDir = NSTemporaryDirectory();
	if (tmpDir != nil) {
		NSString *p = [tmpDir stringByAppendingPathComponent:@"yukino_ci16.log"];
		int fd = open(p.UTF8String, O_WRONLY | O_CREAT | O_APPEND, 0644);
		if (fd >= 0) {
			(void)write(fd, msg, (size_t)n);
			close(fd);
		}
	}
}

static NSDictionary *
ci16_force_software_opts(NSDictionary *options)
{
	NSMutableDictionary *m = options ? [options mutableCopy] : [NSMutableDictionary dictionary];
	if (kCIContextUseSoftwareRenderer != nil) {
		m[kCIContextUseSoftwareRenderer] = @YES;
	} else {
		m[@"use_software_renderer"] = @YES;
	}
	return m;
}

static id
hook_ci_initWithOptions(id self, SEL _cmd, NSDictionary *options)
{
	if (!g_orig_initWithOptions) return nil;
	if (g_ci16_in_hook) {
		return g_orig_initWithOptions(self, _cmd, options);
	}
	g_ci16_in_hook++;
	NSDictionary *sw = ci16_force_software_opts(options);
	ci16_log("ci16[%s]: initWithOptions -> SW\n", getprogname() ?: "?");
	id res = g_orig_initWithOptions(self, _cmd, sw);
	g_ci16_in_hook--;
	return res;
}

static id
hook_ci_contextWithOptions(id self, SEL _cmd, NSDictionary *options)
{
	if (!g_orig_contextWithOptions) return nil;
	if (g_ci16_in_hook) {
		return g_orig_contextWithOptions(self, _cmd, options);
	}
	g_ci16_in_hook++;
	NSDictionary *sw = ci16_force_software_opts(options);
	ci16_log("ci16[%s]: contextWithOptions -> SW\n", getprogname() ?: "?");
	id res = g_orig_contextWithOptions(self, _cmd, sw);
	g_ci16_in_hook--;
	return res;
}

static id
hook_ci_contextWithEAGL(id self, SEL _cmd, id eaglContext)
{
	(void)_cmd;
	(void)eaglContext;
	ci16_log("ci16[%s]: contextWithEAGLContext -> SW\n", getprogname() ?: "?");
	NSDictionary *sw = ci16_force_software_opts(nil);
	if (g_orig_contextWithOptions) {
		g_ci16_in_hook++;
		id res = g_orig_contextWithOptions(self, @selector(contextWithOptions:), sw);
		g_ci16_in_hook--;
		return res;
	}
	return [CIContext contextWithOptions:sw];
}

static id
hook_ci_contextWithEAGLOpts(id self, SEL _cmd, id eaglContext, NSDictionary *options)
{
	(void)_cmd;
	(void)eaglContext;
	ci16_log("ci16[%s]: contextWithEAGLContext:options: -> SW\n", getprogname() ?: "?");
	NSDictionary *sw = ci16_force_software_opts(options);
	if (g_orig_contextWithOptions) {
		g_ci16_in_hook++;
		id res = g_orig_contextWithOptions(self, @selector(contextWithOptions:), sw);
		g_ci16_in_hook--;
		return res;
	}
	return [CIContext contextWithOptions:sw];
}

static id
hook_ci_internalWithEAGLOpts(id self, SEL _cmd, id eaglContext, NSDictionary *options)
{
	(void)_cmd;
	(void)eaglContext;
	if (g_ci16_in_hook > 2) {
		return nil;
	}
	ci16_log("ci16[%s]: internalContextWithEAGLContext:options: -> SW\n", getprogname() ?: "?");
	NSDictionary *sw = ci16_force_software_opts(options);
	g_ci16_in_hook++;
	id res = nil;
	if (g_orig_contextWithOptions) {
		res = g_orig_contextWithOptions(self, @selector(contextWithOptions:), sw);
	} else {
		res = [CIContext contextWithOptions:sw];
	}
	g_ci16_in_hook--;
	return res;
}

static void
yukino_install_ci16_hooks(void)
{
	Class ciCls = objc_getClass("CIContext");
	if (ciCls == Nil) {
		ci16_log("ci16[%s]: CIContext class not found\n", getprogname() ?: "?");
		return;
	}
	Class meta = object_getClass(ciCls);

	Method m_init = class_getInstanceMethod(ciCls, @selector(initWithOptions:));
	if (m_init != NULL) {
		g_orig_initWithOptions = (id (*)(id, SEL, NSDictionary *))method_setImplementation(
		    m_init, (IMP)hook_ci_initWithOptions);
	}
	Method m_ctx = class_getClassMethod(ciCls, @selector(contextWithOptions:));
	if (m_ctx != NULL) {
		g_orig_contextWithOptions = (id (*)(id, SEL, NSDictionary *))method_setImplementation(
		    m_ctx, (IMP)hook_ci_contextWithOptions);
	}
	Method m_eagl = class_getClassMethod(ciCls, sel_registerName("contextWithEAGLContext:"));
	if (m_eagl != NULL) {
		g_orig_contextWithEAGL = (id (*)(id, SEL, id))method_setImplementation(
		    m_eagl, (IMP)hook_ci_contextWithEAGL);
	}
	Method m_eagl_o = class_getClassMethod(ciCls, sel_registerName("contextWithEAGLContext:options:"));
	if (m_eagl_o != NULL) {
		g_orig_contextWithEAGLOpts = (id (*)(id, SEL, id, NSDictionary *))method_setImplementation(
		    m_eagl_o, (IMP)hook_ci_contextWithEAGLOpts);
	}
	Method m_int = class_getClassMethod(ciCls, sel_registerName("internalContextWithEAGLContext:options:"));
	if (m_int != NULL) {
		g_orig_internalWithEAGLOpts = (id (*)(id, SEL, id, NSDictionary *))method_setImplementation(
		    m_int, (IMP)hook_ci_internalWithEAGLOpts);
	}
	(void)meta;
	ci16_log("ci16[%s]: hooks installed (init=%p ctx=%p eagl=%p eaglO=%p int=%p)\n",
	    getprogname() ?: "?",
	    (void *)g_orig_initWithOptions,
	    (void *)g_orig_contextWithOptions,
	    (void *)g_orig_contextWithEAGL,
	    (void *)g_orig_contextWithEAGLOpts,
	    (void *)g_orig_internalWithEAGLOpts);
}

static int
yukino_prog_in_mali_clients(void)
{
	if (access("/System/Library/Extensions/YukinoMaliMetal.publish", R_OK) != 0) {
		return 0;
	}
	const char *prog = getprogname();
	if (!prog || !*prog) {
		return 0;
	}
	FILE *fp = fopen("/System/Library/Extensions/YukinoMaliMetal.clients", "r");
	if (!fp) {
		return 0;
	}
	char line[256];
	int found = 0;
	while (fgets(line, sizeof(line), fp) != NULL) {
		size_t len = strlen(line);
		while (len > 0 && (line[len - 1] == '\n' || line[len - 1] == '\r' ||
		    line[len - 1] == ' ' || line[len - 1] == '\t')) {
			line[--len] = '\0';
		}
		if (len == 0 || line[0] == '#') continue;
		if (strcmp(line, "*") == 0 || strcmp(line, prog) == 0) {
			found = 1;
			break;
		}
	}
	fclose(fp);
	return found;
}

static void
hook_sk_noop_void(id self, SEL _cmd)
{
	(void)self;
	(void)_cmd;
}

static id
hook_sk_return_nil(id self, SEL _cmd)
{
	(void)self;
	(void)_cmd;
	return nil;
}

static Class
hook_sk_layerClass(id self, SEL _cmd)
{
	(void)self;
	(void)_cmd;
	return objc_getClass("CALayer");
}

static void
yukino_install_skview_hooks(void)
{
	Class skCls = objc_getClass("SKView");
	if (skCls == Nil) {
		return;
	}
	if (atomic_exchange(&g_skview_done, 1) != 0) {
		return;
	}
	if (yukino_prog_in_mali_clients()) {
		ci16_log("ci16[%s]: SKView present, Metal allowed -> native\n", getprogname() ?: "?");
		return;
	}

	int hooked = 0;
	Method m_layer = class_getClassMethod(skCls, sel_registerName("layerClass"));
	if (m_layer != NULL) {
		method_setImplementation(m_layer, (IMP)hook_sk_layerClass);
		hooked++;
	}

	static const char *const kNoopSels[] = {
		"_ensureRenderer",
		"_renderContent",
		"renderContent",
		"_renderForTime:",
		"renderForTime:",
		"renderForTime:shouldBlock:",
		"_renderSynchronouslyForTime:preRender:postRender:",
		"_renderSynchronouslyForTime:preRender:postRender:withMTLScheduleHandler:",
		"_vsyncRenderForTime:preRender:postRender:",
		"_renderToIOSurfaceID:scaleFactor:asynchronous:preRender:postRender:",
		"_renderToIOSurfaceID:scaleFactor:asynchronous:waitOnFence:preRender:postRender:",
		"_dispatchRenderToIOSurfaceID:async:onQueue:waitOnFence:preRender:postRender:",
		"_update:",
		"presentScene:",
		"presentScene:transition:",
		"drawRect:",
		"displayLayer:",
		"_caDisplayLinkCallback",
	};
	for (size_t i = 0; i < sizeof(kNoopSels) / sizeof(kNoopSels[0]); i++) {
		Method m = class_getInstanceMethod(skCls, sel_registerName(kNoopSels[i]));
		if (m != NULL) {
			method_setImplementation(m, (IMP)hook_sk_noop_void);
			hooked++;
		}
	}

	static const char *const kNilSels[] = {
		"textureFromNode:",
		"textureFromNode:crop:",
		"textureFromNode:withOptions:",
		"snapshot",
	};
	for (size_t i = 0; i < sizeof(kNilSels) / sizeof(kNilSels[0]); i++) {
		Method m = class_getInstanceMethod(skCls, sel_registerName(kNilSels[i]));
		if (m != NULL) {
			method_setImplementation(m, (IMP)hook_sk_return_nil);
			hooked++;
		}
	}

	ci16_log("ci16[%s]: SKView no-Metal guard installed (hooked=%d)\n",
	    getprogname() ?: "?", hooked);
}

static void
yukino_on_image_added(const struct mach_header *mh, intptr_t slide)
{
	(void)mh;
	(void)slide;
	if (!atomic_load(&g_skview_done)) {
		@autoreleasepool {
			yukino_install_skview_hooks();
		}
	}
}

__attribute__((constructor))
static void
yukino_ci16_init(void)
{
	@autoreleasepool {
		yukino_install_ci16_hooks();
		yukino_install_skview_hooks();
		if (!atomic_load(&g_skview_done)) {
			_dyld_register_func_for_add_image(yukino_on_image_added);
		}
	}
}
