/*****************************************************************************
The Dark Mod GPL Source Code

This file is part of the The Dark Mod Source Code, originally based
on the Doom 3 GPL Source Code as published in 2011.

The Dark Mod Source Code is free software: you can redistribute it
and/or modify it under the terms of the GNU General Public License as
published by the Free Software Foundation, either version 3 of the License,
or (at your option) any later version. For details, see LICENSE.TXT.

Project: The Dark Mod (http://www.thedarkmod.com/)

******************************************************************************/
#version 330 core
#extension GL_ARB_texture_gather: enable

// Screen-space soft shadows for shadow maps, pass 1 (r_shadowMapScreenSoft):
// for every pixel of the light scissor, reconstructs the world position from the depth buffer and stores
// R = hard shadow of the shadow map (1 = lit), G = mean distance from the receiver to the blockers (world units, -1 = none).
// Pass 2 (shadow_filter.frag.glsl) blurs it with the same SSABSS filter that the soft stencil shadows use.

#define STGATILOV_USEGATHER 1
#pragma tdm_include "tdm_utils.glsl"
#define TDM_allow_ARB_texture_gather STGATILOV_USEGATHER
#pragma tdm_include "tdm_shadowmaps.glsl"
#pragma tdm_include "tdm_shadowstencilsoft_ssabss.glsl"	// viewPosFromUvDepth

in vec2 var_TexCoord;
out vec4 FragColor;

uniform sampler2D u_depthTexture;
uniform mat4 u_projectionMatrix;
uniform mat4 u_viewToWorld;	// inverse of the world modelview matrix
uniform vec3 u_globalLightOrigin;
uniform sampler2D u_shadowMap;
uniform vec4 u_shadowRect;
uniform float u_softShadowsRadius;
uniform int u_softShadowsQuality;
uniform int u_cullFront;

void main() {
	vec2 texSize = vec2(textureSize(u_depthTexture, 0));
	vec2 uv = gl_FragCoord.xy / texSize;
	float depth = texelFetch(u_depthTexture, ivec2(gl_FragCoord.xy), 0).r;
	vec3 P_v = viewPosFromUvDepth(u_projectionMatrix, uv, min(depth, 0.999999));
	// geometric normal from depth derivatives (uniform control flow)
	vec3 N_v = cross(dFdx(P_v), dFdy(P_v));
	if (depth >= 1.0) {
		// sky / hole: nothing to shade
		FragColor = vec4(1.0, -1.0, 0.0, 1.0);
		return;
	}
	float nLen = length(N_v);
	N_v = nLen > 1e-8 ? N_v / nLen : normalize(-P_v);
	if (dot(N_v, -P_v) < 0.0)
		N_v = -N_v;

	vec3 worldPos = (u_viewToWorld * vec4(P_v, 1.0)).xyz;
	vec3 worldNormal = normalize(mat3(u_viewToWorld) * N_v);
	vec3 worldFromLight = worldPos - u_globalLightOrigin;

	g_shadowMapCullFrontMargin = SHADOWMAP_CULLFRONT_MARGIN_WORLD;
	vec2 r = computeShadowMapHardAndGap(worldFromLight, worldNormal, u_shadowMap, u_shadowRect, u_softShadowsQuality, u_softShadowsRadius, u_cullFront != 0);
	FragColor = vec4(r, 0.0, 1.0);
}
