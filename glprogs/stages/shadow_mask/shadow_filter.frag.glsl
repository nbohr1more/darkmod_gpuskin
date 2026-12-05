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

// Screen-space soft shadows for shadow maps, pass 2 (r_shadowMapScreenSoft):
// the SSABSS filter of the soft stencil shadows (Zheng & Saito, "Screen space anisotropic blurred soft shadows", 2011),
// applied to the hard shadow + blocker gap of the mask pass. Output R = shadow coefficient (1 = lit).

#define SSABSS_MASK_SAMPLER sampler2D
#define SSABSS_MASK_GAP 1
uniform vec4 u_region;	// pixels written by the mask pass: x1, y1, x2, y2 (inclusive)
#define SSABSS_REGION u_region

float g_ssabssFragZ = 0.0;
float g_ssabssFragW = 1.0;
#define SSABSS_FRAG_Z g_ssabssFragZ
#define SSABSS_FRAG_W g_ssabssFragW

uniform float u_lightRadiusScale;	// declared here because tdm_shadowmaps.glsl is not included
#pragma tdm_include "tdm_utils.glsl"
#pragma tdm_include "tdm_shadowstencilsoft.glsl"

in vec2 var_TexCoord;
out vec4 FragColor;

uniform sampler2D u_maskTexture;
uniform sampler2D u_depthTexture;
uniform mat4 u_projectionMatrix;
uniform vec3 u_lightPosView;	// light origin in view space
uniform float u_softRadius;
uniform int u_softQuality;
uniform int u_debugMode;

void main() {
	vec2 texSize = vec2(textureSize(u_depthTexture, 0));
	vec2 uv = gl_FragCoord.xy / texSize;
	float depth = texelFetch(u_depthTexture, ivec2(gl_FragCoord.xy), 0).r;
	vec3 P_v = viewPosFromUvDepth(u_projectionMatrix, uv, min(depth, 0.999999));
	vec3 N_v = cross(dFdx(P_v), dFdy(P_v));
	if (depth >= 1.0) {
		FragColor = vec4(1.0, 0.0, 0.0, 1.0);
		return;
	}
	float nLen = length(N_v);
	N_v = nLen > 1e-8 ? N_v / nLen : normalize(-P_v);
	if (dot(N_v, -P_v) < 0.0)
		N_v = -N_v;

	// the same shortcut as the light-space filter: no blocker in the search cone of a lit pixel means no penumbra reaches it
	vec2 maskHere = texelFetch(u_maskTexture, ivec2(gl_FragCoord.xy), 0).rg;
	if (u_debugMode == 1) { FragColor = vec4(maskHere.r, 0.0, 0.0, 1.0); return; }
	if (u_debugMode == 2) { FragColor = vec4(maskHere.g < 0.0 ? 0.0 : clamp(maskHere.g / 50.0, 0.02, 1.0), 0.0, 0.0, 1.0); return; }
	if (maskHere.r > 0.999 && maskHere.g < 0.0) {
		FragColor = vec4(1.0, 0.0, 0.0, 1.0);
		return;
	}
	if (u_debugMode == 3) { FragColor = vec4(0.0, 0.0, 0.0, 1.0); return; }

	g_ssabssFragZ = depth;
	g_ssabssFragW = 1.0 / max(-P_v.z, 1e-3);	// w of clip space = eye distance
	// the "object" space of the filter is the view space here: identity modelview
	vec3 objectToLight = u_lightPosView - P_v;
	float shadow = computeStencilSoftShadow(
		u_maskTexture, u_depthTexture,
		objectToLight, N_v,
		mat4(1.0), u_projectionMatrix,
		u_softQuality, u_softRadius,
		u_maskTexture, ivec2(-1, -1), vec4(0.0)
	);
	FragColor = vec4(shadow, g_ssabssDbgGap, 0.0, 1.0);	// G: blocker gap used for the width (capture diagnostic)
}
