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
#extension GL_ARB_texture_query_lod: enable
#extension GL_ARB_texture_gather: enable

#define STGATILOV_USEGATHER 1

out vec4 FragColor;
uniform int u_shadowCapture;	// r_shadowCapture: output the shadow term of this light only (R = lit, G = drawn)

#pragma tdm_include "tdm_utils.glsl"
#pragma tdm_include "stages/interaction/interaction.common.fs.glsl"
#define TDM_allow_ARB_texture_gather STGATILOV_USEGATHER
#define SHADOWMAP_NO_FALL_ANGLE_LIMITER 1
#pragma tdm_include "tdm_shadowmaps.glsl"	// declares u_lightRadiusScale, used by the soft stencil code below too
#pragma tdm_include "tdm_shadowstencilsoft.glsl"

uniform vec4 u_shadowRect;
uniform sampler2D u_shadowMap;
uniform int u_alphaSoftShadowsQuality;

in vec3 var_LightDirWorld;

uniform usampler2D u_stencilTexture;
uniform sampler2D u_depthTexture;

uniform sampler2D u_stencilMipmapsTexture;
uniform ivec2 u_stencilMipmapsLevel;
uniform vec4 u_stencilMipmapsScissor;

// r_shadows 3: analytic penumbra wedges (stencil_wedge.*) are accumulated in the penumbra texture as a signed delta of occlusion;
// u_penumbraMode: 2 = wedge delta added to binary stencil, 3 = stencil counts overlapping volumes
uniform int u_penumbraMode;

// post-blur of the wedge result at shadow edges, in pixels at 1080p (scaled with resolution). Stands for the natural softening
// of real shadows by bounce light and the finite size of the light: no analytic shadow edge is ever perfectly sharp.
// ~3 px at 1080p is a 0.1 degree penumbra seen from a 1.8 m eye distance at about 1 m from the occluder. 0 = off
#define WEDGE_MIN_BLUR_PX 3.1	// minimum blur of wedge shadow edges in pixels at 1080p (approximates bounce light)
#define WEDGE_FALLBACK_INNER 0.3	// fallback (SSABSS) shadows: pixels inside the stencil shadow are never brighter than this
uniform float u_wedgeLodDist;	// view distance beyond which the filtered stencil shadows replace wedges (0 = never)
uniform sampler2D u_penumbraTexture;	// R = wedge delta of occlusion, G = wedge coverage

float wedgeLinearZ(float depth) {
	return -u_projectionMatrix[3][2] / (2.0 * depth - 1.0 + u_projectionMatrix[2][2]);
}

float evalRawWedgeOcc(ivec2 coord, ivec2 texMax, out uint stVal, out float occ) {
	ivec2 c = clamp(coord, ivec2(0), texMax);
	stVal = texelFetch(u_stencilTexture, c, 0).r;
	float baseOcc = (u_penumbraMode == 3)
		? (stVal > 128u ? float(stVal - 128u) : 0.0)
		: (stVal > 128u ? 1.0 : 0.0);
	float delta = texelFetch(u_penumbraTexture, c, 0).r;
	occ = baseOcc + delta;
	return delta;
}

float evalStitchedWedgeOcc(ivec2 coord, ivec2 texMax, out bool nearEdge) {
	uint stC;
	float occC;
	float deltaC = evalRawWedgeOcc(coord, texMax, stC, occC);

	const ivec2 offs[4] = ivec2[4](ivec2(-1, 0), ivec2(1, 0), ivec2(0, -1), ivec2(0, 1));
	uint stN[4];
	float occN[4];
	float deltaN[4];
	bool hasHigher = false;
	bool hasLowerOpen = false;
	nearEdge = (abs(deltaC) > 1e-4) || (occC > 0.001 && occC < 0.999);

	for (int i = 0; i < 4; ++i) {
		deltaN[i] = evalRawWedgeOcc(coord + offs[i], texMax, stN[i], occN[i]);
		if (stN[i] != stC || abs(deltaN[i]) > 1e-4)
			nearEdge = true;
		if (stN[i] > stC)
			hasHigher = true;
		if (stN[i] < stC && occN[i] < 0.95)
			hasLowerOpen = true;
	}

	if (occC < -0.005 && hasHigher) {
		occC += 1.0;
	} else if (occC > 1.005 && deltaC > 0.005 && hasLowerOpen) {
		occC -= 1.0;
	} else {
		float oC = clamp(occC, 0.0, 1.0);
		for (int p = 0; p < 2; ++p) {
			int a = p * 2;
			int b = p * 2 + 1;
			float oA = clamp(occN[a], 0.0, 1.0);
			float oB = clamp(occN[b], 0.0, 1.0);
			if (abs(oA - oB) < 0.25 && abs(oC - 0.5 * (oA + oB)) > 0.45) {
				bool hasStJump = (stN[a] != stC) || (stN[b] != stC);
				bool hasDeltaJump = (abs(deltaN[a] - deltaC) > 0.45) || (abs(deltaN[b] - deltaC) > 0.45);
				if (hasStJump && hasDeltaJump) {
					occC = 0.5 * (oA + oB);
					break;
				}
			}
		}
	}
	return clamp(occC, 0.0, 1.0);
}

float evalStitchedWedgeOccTap(ivec2 coord, ivec2 texMax) {
	bool unused;
	return evalStitchedWedgeOcc(coord, texMax, unused);
}

float sampleWedgeSoftShadow(ivec2 coord, vec3 objectNormal) {
	ivec2 texMax = textureSize(u_stencilTexture, 0) - ivec2(1);
	ivec2 depthMax = textureSize(u_depthTexture, 0) - ivec2(1);
	bool nearEdge;
	float occCenter = evalStitchedWedgeOcc(coord, texMax, nearEdge);
	float minBlurPx = WEDGE_MIN_BLUR_PX * float(textureSize(u_stencilTexture, 0).y) / 1080.0;
	if (minBlurPx <= 0.0 || !nearEdge)
		return occCenter;

	float dCenter = texelFetch(u_depthTexture, clamp(coord, ivec2(0), depthMax), 0).r;
	if (dCenter >= 0.99999)
		return occCenter;
	float zCenter = wedgeLinearZ(dCenter);
	float zTol = 0.03 * abs(zCenter);

	vec3 viewN = mat3(u_modelViewMatrix) * objectNormal;
	float vnLen = length(viewN);
	viewN = vnLen > 1e-5 ? (viewN / vnLen) : vec3(0.0, 0.0, 1.0);
	vec3 up = abs(viewN.z) < 0.9 ? vec3(0.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0);
	vec3 T = normalize(cross(viewN, up));
	vec3 B = cross(viewN, T);
	vec2 axis0 = T.xy * minBlurPx;
	vec2 axis1 = B.xy * minBlurPx;

	const vec2 taps[4] = vec2[4](
		vec2( 0.866,  0.5),
		vec2(-0.5,    0.866),
		vec2(-0.866, -0.5),
		vec2( 0.5,   -0.866)
	);

	float sumOcc = occCenter;
	float sumW = 1.0;
	for (int i = 0; i < 4; ++i) {
		ivec2 tc = clamp(ivec2(round(vec2(coord) + taps[i].x * axis0 + taps[i].y * axis1)), ivec2(0), texMax);
		float dTap = texelFetch(u_depthTexture, clamp(tc, ivec2(0), depthMax), 0).r;
		if (dTap >= 0.99999)
			continue;
		float zTap = wedgeLinearZ(dTap);
		if (abs(zTap - zCenter) > zTol)
			continue;
		sumOcc += evalStitchedWedgeOccTap(tc, texMax);
		sumW += 1.0;
	}
	return sumOcc / sumW;
}

void main() {
	InteractionGeometry props;
	vec3 worldParallax;
	FragColor.rgb = computeInteraction(props, worldParallax);

	vec3 objectToLight = var_TangentBitangentNormalMatrix * var_LightDirLocal;
	vec3 objectNormal = var_TangentBitangentNormalMatrix[2];

	float captureShadow = 1.0;
	if (checkFlag(u_flags, SFL_INTERACTION_SHADOWS) && u_softShadowsQuality > 0) {
		float softShadow;
		bool useWedgePath = u_penumbraMode >= 2;
		bool fallbackInShadow = false;
		float wedgeW = useWedgePath ? 1.0 : 0.0;	// weight of the wedge result, the rest is the filtered stencil shadow (SSABSS)
		if (wedgeW > 0.0 && u_wedgeLodDist > 0.0) {
			// distant: filtered stencil shadows are cheaper and the penumbra is sub-pixel anyway (blend over the last 20%)
			float viewDist = abs(wedgeLinearZ(gl_FragCoord.z));
			wedgeW = 1.0 - smoothstep(0.8 * u_wedgeLodDist, u_wedgeLodDist, viewDist);
		}
		if (wedgeW > 0.0) {
			// stencil edge without wedges around: the caster has no GPU shadow volume (precomputed, CPU), filter it instead.
			// Blended by the wedge coverage so that there is no seam where the wedges of an edge end
			ivec2 c = ivec2(gl_FragCoord.xy);
			ivec2 texMax = textureSize(u_stencilTexture, 0) - ivec2(1);
			const ivec2 offs[8] = ivec2[8](ivec2(-3, 0), ivec2(3, 0), ivec2(0, -3), ivec2(0, 3), ivec2(-2, -2), ivec2(2, -2), ivec2(-2, 2), ivec2(2, 2));
			uint stC = texelFetch(u_stencilTexture, c, 0).r;
			float cov = texelFetch(u_penumbraTexture, c, 0).g;
			bool edge = false;
			for (int i = 0; i < 8; ++i) {
				ivec2 tc = clamp(c + offs[i], ivec2(0), texMax);
				edge = edge || texelFetch(u_stencilTexture, tc, 0).r != stC;
				cov += texelFetch(u_penumbraTexture, tc, 0).g;
			}
			if (edge) {
				wedgeW = min(wedgeW, clamp(cov * 0.5, 0.0, 1.0));
				fallbackInShadow = stC > 128u;
			}
		}
		softShadow = 1.0;
		if (wedgeW > 0.0)
			softShadow = 1.0 - sampleWedgeSoftShadow(ivec2(gl_FragCoord.xy), objectNormal);
		if (u_penumbraMode < 2 || wedgeW < 1.0) {
			float ssabssShadow = computeStencilSoftShadow(
				u_stencilTexture, u_depthTexture,
				objectToLight, objectNormal,
				u_modelViewMatrix, u_projectionMatrix,
				u_softShadowsQuality, u_softShadowsRadius,
				u_stencilMipmapsTexture, u_stencilMipmapsLevel, u_stencilMipmapsScissor
			);
			// the filtered shadow may only feather outwards: blurring thin shadowed features (ropes, straw) lightens them into
			// light lines, so pixels inside the stencil shadow are limited
			if (fallbackInShadow)
				ssabssShadow = min(ssabssShadow, WEDGE_FALLBACK_INNER);
			softShadow = u_penumbraMode < 2 ? ssabssShadow : mix(ssabssShadow, softShadow, wedgeW);
		}
		captureShadow = softShadow;
		FragColor.rgb *= softShadow;
	}
	// alpha-tested casters (foliage, grates) are not in stencil: they are in a small shadow map
	// (skipped if the pixel is already unlit: facing away, or in the stencil shadow)
	if (checkFlag(u_flags, SFL_INTERACTION_SHADOWS) && checkFlag(u_flags, SFL_INTERACTION_ALPHA_SHADOW) && any(greaterThan(FragColor.rgb, vec3(0.0)))) {
		vec3 worldNormal = mat3(u_modelMatrix) * var_TangentBitangentNormalMatrix[2];
		if (props.localN.z < 0.0)	// #5862: reverse-sided material with Z < 0 normalmap
			worldNormal = -worldNormal;
		// thin two-sided casters (grates) are lit from both sides: the normal must face the light,
		// otherwise the shadow map code treats the back side as unlit (fallAngleLimiter = 0)
		if (dot(worldNormal, var_LightDirWorld) < 0.0)
			worldNormal = -worldNormal;
		float alphaCoeff = computeShadowMapCoefficient(
			-var_LightDirWorld, worldNormal,
			u_shadowMap, u_shadowRect,
			u_alphaSoftShadowsQuality, u_softShadowsRadius,	// PCSS (contact hardening) of the shadow map code, independent of stencil softness
			false	// alpha page is rendered two-sided, no cull-front tricks
		);
		FragColor.rgb *= alphaCoeff;
		captureShadow *= alphaCoeff;
	}
	FragColor.a = 1.0;
	if (u_shadowCapture != 0)
		FragColor = vec4(captureShadow, 1.0, g_ssabssDbgGap, 1.0);
}
