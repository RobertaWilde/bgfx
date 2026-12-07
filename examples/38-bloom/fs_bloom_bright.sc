$input v_texcoord0

/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include "../common/common.sh"

SAMPLER2D(s_tex, 0);

uniform vec4 u_pixelSize;
uniform vec4 u_bloomParams; // x: threshold, y: soft knee

void main()
{
	vec2 halfpixel = 0.5 * vec2(u_pixelSize.x, u_pixelSize.y);
	vec2 onepixel  = 1.0 * vec2(u_pixelSize.x, u_pixelSize.y);
	vec2 uv        = v_texcoord0.xy;

	vec3 color = vec3_splat(0.0);

	color += (4.0 / 32.0) * texture2D(s_tex, uv).rgb;

	color += (4.0 / 32.0) * texture2D(s_tex, uv + vec2(-halfpixel.x, -halfpixel.y) ).rgb;
	color += (4.0 / 32.0) * texture2D(s_tex, uv + vec2(+halfpixel.x, +halfpixel.y) ).rgb;
	color += (4.0 / 32.0) * texture2D(s_tex, uv + vec2(+halfpixel.x, -halfpixel.y) ).rgb;
	color += (4.0 / 32.0) * texture2D(s_tex, uv + vec2(-halfpixel.x, +halfpixel.y) ).rgb;

	color += (2.0 / 32.0) * texture2D(s_tex, uv + vec2(+onepixel.x, 0.0) ).rgb;
	color += (2.0 / 32.0) * texture2D(s_tex, uv + vec2(-onepixel.x, 0.0) ).rgb;
	color += (2.0 / 32.0) * texture2D(s_tex, uv + vec2(0.0, +onepixel.y) ).rgb;
	color += (2.0 / 32.0) * texture2D(s_tex, uv + vec2(0.0, -onepixel.y) ).rgb;

	color += (1.0 / 32.0) * texture2D(s_tex, uv + vec2(+onepixel.x, +onepixel.y) ).rgb;
	color += (1.0 / 32.0) * texture2D(s_tex, uv + vec2(-onepixel.x, +onepixel.y) ).rgb;
	color += (1.0 / 32.0) * texture2D(s_tex, uv + vec2(+onepixel.x, -onepixel.y) ).rgb;
	color += (1.0 / 32.0) * texture2D(s_tex, uv + vec2(-onepixel.x, -onepixel.y) ).rgb;

	float threshold = max(u_bloomParams.x, 0.0);
	float softKnee  = max(u_bloomParams.y, 0.0);
	float lum       = luma(max(color, vec3_splat(0.0) ) ).x;
	float weight    = 0.0;

	if (lum > threshold)
	{
		if (softKnee > 0.0
		&&  lum < threshold + softKnee)
		{
			float t = (lum - threshold) / softKnee;
			weight = t * t * (3.0 - 2.0 * t);
		}
		else
		{
			weight = 1.0;
		}
	}

	// Scale the complete RGB triplet to preserve hue. Per-channel subtraction is
	// what turns a thresholded highlight into a flat gray contribution.
	gl_FragColor = vec4(color * weight, 1.0);
}
