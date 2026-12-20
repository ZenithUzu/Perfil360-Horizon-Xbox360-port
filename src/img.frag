#version 450
// The atlas's texel times the tint, blended over what's drawn by its alpha.
layout(location = 0) in vec2 v_uv;
layout(location = 1) in vec4 v_tint;
layout(location = 0) out vec4 o_color;
layout(set = 0, binding = 0) uniform sampler2D u_atlas;

void main()
{
	o_color = texture(u_atlas, v_uv) * v_tint;
}
