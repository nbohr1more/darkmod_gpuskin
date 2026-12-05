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

#pragma tdm_include "tdm_utils.glsl"
#pragma tdm_include "tdm_shadowstencilsoft_ssabss.glsl"

flat in vec3 g_v0;
flat in vec3 g_v1;
flat in vec3 g_nSide;
flat in float g_R;

out vec4 FragColor;

uniform sampler2D u_depthTexture;
uniform mat4 u_projectionMatrix;
uniform vec3 u_lightPosView;
uniform float u_softRadius;
uniform float u_selfBiasPx;	// edges closer than this (pixels at the receiver) along the ray to the light do not count: the receiver is the caster itself

// the pixel is inside a rasterized wedge quad, so this edge has wedges, even if they add nothing here: the interaction shader
// uses the g channel to tell it from casters without wedges (those get the filtered stencil shadows instead)
#define WEDGE_SKIP { FragColor = vec4(0.0, 1.0, 0.0, 1.0); return; }

void main() {
	vec2 texSize = vec2(textureSize(u_depthTexture, 0));
	vec2 uv = gl_FragCoord.xy / texSize;
	float depth = texelFetch(u_depthTexture, ivec2(gl_FragCoord.xy), 0).r;
	if (depth >= 0.99999)
		discard;

	vec3 P = viewPosFromUvDepth(u_projectionMatrix, uv, depth);
	vec3 toLight = u_lightPosView - P;
	float distL = length(toLight);
	float R = max(g_R, 0.01);
	if (distL <= R)
		WEDGE_SKIP;
	vec3 dirL = toLight / distL;

	float dA = dot(g_v0 - P, dirL);
	float dB = dot(g_v1 - P, dirL);
	// a receiver next to an edge of its own surface sees that edge almost at distance 0 and would get a bright/dark line there
	float pixelWorld = abs(P.z) * 2.0 / (u_projectionMatrix[1][1] * texSize.y);
	float lo = max(max(1e-3 * distL, 1e-4), u_selfBiasPx * pixelWorld);
	float hi = distL - max(1e-4 * distL, 1e-5);
	if (hi <= lo)
		WEDGE_SKIP;

	float tMin = 0.0;
	float tMax = 1.0;
	float dd = dB - dA;
	if (abs(dd) < 1e-7) {
		if (dA < lo || dA > hi)
			WEDGE_SKIP;
	} else {
		float t1 = (lo - dA) / dd;
		float t2 = (hi - dA) / dd;
		float enterLo = dd > 0.0 ? t1 : -1e9;
		float exitLo  = dd < 0.0 ? t1 :  1e9;
		float enterHi = dd < 0.0 ? t2 : -1e9;
		float exitHi  = dd > 0.0 ? t2 :  1e9;
		tMin = max(tMin, max(enterLo, enterHi));
		tMax = min(tMax, min(exitLo, exitHi));
		if (tMin >= tMax)
			WEDGE_SKIP;
	}

	vec3 c0 = mix(g_v0, g_v1, tMin);
	vec3 c1 = mix(g_v0, g_v1, tMax);
	float dc0 = dot(c0 - P, dirL);
	float dc1 = dot(c1 - P, dirL);
	if (dc0 <= 1e-6 || dc1 <= 1e-6)
		WEDGE_SKIP;

	vec3 up = abs(dirL.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
	vec3 tangent = normalize(cross(dirL, up));
	vec3 bitangent = cross(dirL, tangent);

	vec3 hit0 = P + (c0 - P) * (distL / dc0) - u_lightPosView;
	vec3 hit1 = P + (c1 - P) * (distL / dc1) - u_lightPosView;
	vec2 a = vec2(dot(hit0, tangent), dot(hit0, bitangent)) / R;
	vec2 b = vec2(dot(hit1, tangent), dot(hit1, bitangent)) / R;

	vec2 d2 = b - a;
	float A = dot(d2, d2);
	if (A < 1e-10)
		WEDGE_SKIP;

	float invLen = inversesqrt(A);
	vec2 dUnit = d2 * invLen;
	float tProj = -dot(a, dUnit);
	vec2 closest = a + tProj * dUnit;
	float h2 = 1.0 - dot(closest, closest);
	if (h2 <= 0.0)
		WEDGE_SKIP;

	float halfChord = sqrt(h2) * invLen;
	float tMid = tProj * invLen;
	float u0 = clamp(tMid - halfChord, 0.0, 1.0);
	float u1 = clamp(tMid + halfChord, 0.0, 1.0);
	if (u1 <= u0 + 1e-6)
		WEDGE_SKIP;

	vec2 p0 = a + u0 * d2;
	vec2 p1 = a + u1 * d2;
	float cu = p0.x * p1.y - p0.y * p1.x;
	float ddot = dot(p0, p1);
	if (abs(cu) < 1e-6 && ddot < 0.0) {
		float cOrig = a.x * b.y - a.y * b.x;
		cu = (cOrig >= 0.0) ? 1e-6 : -1e-6;
	}
	float theta = (abs(cu) + abs(ddot) > 1e-8) ? atan(cu, ddot) : 0.0;
	float delta = (cu - theta) / 6.28318530718;

	FragColor = vec4(delta, 1.0, 0.0, 1.0);	// g: coverage, tells the interaction that this edge has wedges
}