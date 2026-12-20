#version 450
// A corner of an image's quad, 0 or 1 across and down; the push constants place it and pick its part of the atlas.
layout(location = 0) in vec2 a_corner;
layout(location = 0) out vec2 v_uv;
layout(location = 1) out vec4 v_tint;
layout(push_constant) uniform Push { vec4 rect; vec4 uv; vec4 tint; } pc;

void main()
{
	gl_Position = vec4(pc.rect.xy + a_corner * pc.rect.zw, 0.0, 1.0);
	v_uv = pc.uv.xy + a_corner * pc.uv.zw;
	v_tint = pc.tint;
}
