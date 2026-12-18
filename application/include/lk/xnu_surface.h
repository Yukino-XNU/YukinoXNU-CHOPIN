/*
MIT License

Copyright (c) 2026 dipa-studio

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.

 * Adapted from ios-sweet 45263bee51df (IOSurface/display ABI).
 */
/*
 * Built-in IOSurface for YUKINO (see YukinoSurface.cpp).
 *
 * Shared with YukinoFramebuffer.cpp: the framebuffer looks surfaces up by
 * id when a swap names them. The default drawing surface is cached RAM;
 * the physical scanout is private to the framebuffer driver.
 */
#ifndef _YUKINO_SURFACE_H
#define _YUKINO_SURFACE_H

#include <pexpert/arm64/board_config.h>

#if defined(YUKINO_EXPERIMENTAL_CLANG)
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <libkern/c++/OSObject.h>
#include <libkern/c++/OSDictionary.h>
#include <mach/mach_types.h>

#define YUKINO_SURFACE_MAX_PLANES        20

struct yukino_surface_plane {
	uint32_t width, height, bytesPerRow, offset, size;
	uint16_t bytesPerElement;
	uint8_t  elementWidth, elementHeight;
};

class YukinoSurface : public OSObject {
	OSDeclareDefaultStructors(YukinoSurface);

public:
	uint32_t id;
	uint32_t width, height, bytesPerRow, offset, pixelFormat, allocSize;
	uint16_t bytesPerElement;
	uint8_t  elementWidth, elementHeight;
	uint32_t cacheMode, planeCount, parentID;
	struct yukino_surface_plane planes[YUKINO_SURFACE_MAX_PLANES];

	IOMemoryDescriptor       *memory;       /* pixels (buffer or physical) */
	IOOptionBits              mapCache;     /* cache mode for user mappings */
	IOBufferMemoryDescriptor *state;        /* shared state page, read-only for users */
	IOMemoryMap              *kernelMap;    /* lazily created for kernel copies */
	OSDictionary             *values;       /* bounded per-surface attachments */

	bool init() APPLE_KEXT_OVERRIDE { return OSObject::init(); }
	void free() APPLE_KEXT_OVERRIDE;

	/* Kernel address of the pixels (mapped on first use), or 0. */
	uintptr_t kernelAddress();
    void beginDisplayUse();
    void endDisplayUse();
};

/* Retained surface for an id, or NULL. */
YukinoSurface *yukino_surface_copy(uint32_t id);

/*
 * Publish physical memory (the panel framebuffer) as a surface. Returns a
 * retained surface that stays in the id table until released by the caller
 * and every user.
 */
YukinoSurface *yukino_surface_create_physical(uint64_t phys, uint32_t width,
    uint32_t height, uint32_t bytesPerRow, uint32_t pixelFormat);
YukinoSurface *yukino_surface_create_buffer(uint32_t width,uint32_t height,
    uint32_t bytesPerRow,uint32_t pixelFormat);

/* Send right for the surface in task (IOSurfaceLookupFromMachPort). */
mach_port_name_t yukino_surface_port_in_task(YukinoSurface *surface, task_t task);

#endif /* YUKINO */
#endif /* _YUKINO_SURFACE_H */
