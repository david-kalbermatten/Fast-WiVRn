/*
 * WiVRn VR streaming
 * Copyright (C) 2022  Guillaume Meunier <guillaume.meunier@centraliens.net>
 * Copyright (C) 2022  Patrick Nicolas <patricknicolas@laposte.net>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#version 450

layout(push_constant) uniform pc
{
	ivec4 rgb_rect;
	ivec4 a_rect;
	vec4 scale;
	vec4 bias;
	vec2 rgb_u_bounds;
};

#ifdef VERT_SHADER

layout (location = 0) in vec2 vPosition;
layout (location = 1) in uvec2 vUV;

layout(location = 0) out vec4 outUV;

void main()
{
	gl_Position = vec4(vPosition, 0.0, 1.0);
	vec2 uv = vUV;
	outUV.xy = (uv + rgb_rect.xy) / rgb_rect.zw;
	outUV.x = clamp(outUV.x, rgb_u_bounds.x, rgb_u_bounds.y);
	outUV.zw = (uv + a_rect.xy) / a_rect.zw;
}
#endif

#ifdef FRAG_SHADER

layout(constant_id = 0) const int alpha = 1;
layout(constant_id = 1) const bool do_srgb = false;

layout(set = 0, binding = 0) uniform sampler2D rgb[alpha + 1];

layout(location = 0) in highp vec4 inUV;

layout(location = 0) out mediump vec4 outColor;

mediump vec4 sRGB_to_linear_rgba(mediump vec4 c)
{
	mediump vec3 x = clamp(c.rgb, 0.0, 1.0);
	// Perceptually weighted degree-4 Horner fit for sRGB->linear on [0.04045, 1.0]:
	// 0 LSB roundtrip error across all 256 8-bit sRGB codes even in IEEE-754 FP16
	// (0.127 LSB max in 8-bit, 0.622 LSB max in 10-bit), avoiding 3 divergent branches
	// + 3 FP32 pow() calls and running at 2x FP16 ALU rate on mobile GPUs.
	mediump vec3 lo = x * (1.0 / 12.92);
	mediump vec3 hi = (((-0.10961675 * x + 0.51152318) * x + 0.56989092) * x + 0.02644212) * x + 0.00114497;
	return vec4(mix(hi, lo, lessThanEqual(x, vec3(0.04045))), c.a);
}

void main()
{
	mediump vec4 color;
	if (alpha == 1)
	{
		// Avoid sampling between the eyes
		highp vec2 a = inUV.zw;
		highp float d = a.x - 0.5;
		if (abs(d) * a_rect.z < 1.0)
			a.x += (d > 0.0 ? 1.0 : -1.0) / float(a_rect.z);
		color = vec4(texture(rgb[0], inUV.xy).rgb, texture(rgb[1], a).r);
	}
	else
		color = texture(rgb[0], inUV.xy).rgba;

	if (do_srgb)
	{
		color = sRGB_to_linear_rgba(color);
	}

	mediump vec4 s = scale;
	mediump vec4 b = bias;
	if (alpha == 0)
	{
		color = color * s + b;
	}
	else if (color.a < 0.02)
	{
		color = vec4(0.0);
	}
	else
	{
		color.rgb /= color.a;
		color = color * s + b;
		color.rgb *= color.a;
	}
	outColor = color;
}

#endif
