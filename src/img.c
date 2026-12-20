#include "img.h"

#include <string.h>

#include "assets.h"
#include "perfil360_shaders.h"
#include "xsdk/gpu.h"
#include "xsdk/log.h"
#include "xsdk/shader.h"
#include "xsdk/texture.h"

// The atlas, built by tools/make_assets.py, linked into the .xex.
__asm__(".section .rodata\n.balign 4096\n.globl atlas_texels\natlas_texels:\n.incbin \"" ATLAS_BIN "\"\n.previous");
extern const uint32_t atlas_texels[];

static XsdkShader vertex, pixel;
static XsdkTexture atlas;
static XsdkSamplerState sampler;
static XsdkBlendState blend;
static volatile uint32_t *corners;
static float target_w, target_h;

static const XsdkVertexElement layout[] = {
	{ .usage = XSDK_USAGE_POSITION, .format = XSDK_VERTEX_FLOAT2, .offset_bytes = 0 },
};

bool img_open(uint32_t width, uint32_t height)
{
	target_w = (float)width, target_h = (float)height;
	NTSTATUS st = xsdk_shader_load(&vertex, img_vert.container, img_vert.container_bytes);
	if (NT_SUCCESS(st))
		st = xsdk_shader_load(&pixel, img_frag.container, img_frag.container_bytes);
	if (NT_SUCCESS(st))
		st = xsdk_shader_set_vertex_layout(&vertex, layout, 1, (const uint32_t[]){ 8 });
	if (NT_SUCCESS(st))
		st = xsdk_texture_create(&atlas, XSDK_FORMAT_A8R8G8B8, ATLAS_SIZE, ATLAS_SIZE, 1, true);
	if (!NT_SUCCESS(st)) {
		xsdk_log_write("img: the shaders or the atlas failed: 0x%08X", (unsigned)st);
		return false;
	}
	xsdk_texture_upload(&atlas, 0, atlas_texels, ATLAS_SIZE * 4);
	xsdk_gpu_invalidate(atlas.address, atlas.size_bytes);
	const XsdkSampler s = { .mag_filter = XSDK_FILTER_LINEAR, .min_filter = XSDK_FILTER_LINEAR,
		.mip_filter = XSDK_FILTER_POINT, .address_u = XSDK_ADDRESS_CLAMP, .address_v = XSDK_ADDRESS_CLAMP };
	xsdk_texture_sampler_state(&sampler, &s);
	const XsdkBlend b = { .color_source = XSDK_BLEND_SRC_ALPHA, .color_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.color_op = XSDK_BLEND_OP_ADD, .alpha_source = XSDK_BLEND_ONE, .alpha_dest = XSDK_BLEND_ONE_MINUS_SRC_ALPHA,
		.alpha_op = XSDK_BLEND_OP_ADD, .write_mask = XSDK_WRITE_ALL };
	xsdk_gpu_blend_state(&blend, &b);
	corners = xsdk_gpu_alloc(64);
	if (!corners)
		return false;
	static const float quad[8] = { 0, 0, 1, 0, 0, 1, 1, 1 };
	for (int i = 0; i < 8; i++) {
		uint32_t word;
		memcpy(&word, &quad[i], 4);
		corners[i] = word;
	}
	xsdk_gpu_invalidate(xsdk_gpu_address(corners), 32);
	return true;
}

void img_draw(int id, int x, int y, int w, int h, uint32_t argb)
{
	if (id < 0 || id >= IMG_COUNT || !corners)
		return;
	const AtlasRect *r = &atlas_rects[id];
	if (!w)
		w = r->w;
	if (!h)
		h = r->h;
	// Pixels to clip space, which is y up.
	const float push[12] = {
		x / target_w * 2 - 1, 1 - y / target_h * 2, w / target_w * 2, -h / target_h * 2,
		(float)r->x / ATLAS_SIZE, (float)r->y / ATLAS_SIZE, (float)r->w / ATLAS_SIZE, (float)r->h / ATLAS_SIZE,
		(argb >> 16 & 0xFF) / 255.0f, (argb >> 8 & 0xFF) / 255.0f, (argb & 0xFF) / 255.0f, (argb >> 24) / 255.0f,
	};
	xsdk_gpu_set_shaders(&vertex, &pixel);
	xsdk_built_shader_set_literals(&img_vert);
	xsdk_built_shader_set_literals(&img_frag);
	xsdk_gpu_set_blend(&blend);
	xsdk_gpu_set_vertex_constants(IMG_VERT_PUSH, push, IMG_VERT_PUSH_REGISTERS);
	xsdk_gpu_set_texture(IMG_FRAG_SAMPLER_0_0, &atlas, &sampler);
	xsdk_gpu_set_vertices(0, xsdk_gpu_address(corners), 32);
	xsdk_gpu_draw(XSDK_PRIMITIVE_TRIANGLE_STRIP, 4);
}
