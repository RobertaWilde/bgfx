$input v_texcoord0

/*
 * Copyright 2011-2026 Branimir Karadzic. All rights reserved.
 * License: https://github.com/bkaradzic/bgfx/blob/master/LICENSE
 */

#include "../common/common.sh"

SAMPLER2D(s_tex, 0);

uniform vec4 u_weight; // x: normalized level weight * bloom intensity

void main()
{
	gl_FragColor = texture2D(s_tex, v_texcoord0.xy) * u_weight.x;
}
