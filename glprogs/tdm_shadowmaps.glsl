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

#pragma tdm_include "tdm_utils.glsl"
#pragma tdm_include "tdm_poissondisk.glsl"  // note: adds uniform

// 0 = legacy: the same Poisson pattern for every pixel, uniform weights
// 1 = the pattern is rotated by a per-pixel angle (bands become fine noise) and samples are weighted by a tent (smoother penumbra edge)
uniform float u_softShadowsFilter;

// Physical light radius = r_softShadowsRadius * r_softShadowsLightRadiusScale: the same radius as stencil wedges and SSABSS.
// Penumbra width = radius * gap / blockerDistFromLight, where the radius seen from the blocker is at least u_shadowMapMinAngle *
// blockerDistFromLight (r_softShadowsWedgeMinAngle, as in the wedges): width >= minAngle * gap
uniform float u_lightRadiusScale;
uniform float u_shadowMapMinAngle;
uniform float u_shadowMapSearchScale;	// r_shadowMapScreenSoftSearch: scale of the blocker search angle of the screen-space mask pass (0 = 1)
uniform float u_shadowMapMinBlurTexels;	// r_shadowMapMinBlurTexels
// the old radius (0.35 * r_softShadowsRadius) still sizes the blocker search cone and the cap of the blur angle
#define SOFT_SHADOWS_RADIUS_SCALE 0.35

// angle (as seen from the light) of the penumbra of a blocker at blockerZ from the light, gap = distance from the blocker to the receiver
float softShadowBlurAngle(float radius, float gap, float blockerZ, float lightDist) {
	return max(radius / max(blockerZ, 1e-4), u_shadowMapMinAngle) * gap / lightDist;
}

// r_shadowMapCullFront: the map holds back faces, a pixel is shadowed by a back face up to this share of the normal error margin BEHIND it.
// That also shadows thin double-sided surfaces (a feather) by their own back face: acne / dark surface. Lower = less of that, but more light
// leaks next to contact. 0.5 = original. Negative = back faces behind the pixel are never blockers (the usual depth test).
// Static world surfaces use _WORLD (they hold the contact leaks), moveable entities use _ENTITY (they are often thin: feathers, cloth, leaves)
#define SHADOWMAP_CULLFRONT_MARGIN_WORLD 0.5
#define SHADOWMAP_CULLFRONT_MARGIN_ENTITY -0.0995
float g_shadowMapCullFrontMargin = SHADOWMAP_CULLFRONT_MARGIN_WORLD;	// set by the caller

mat2 softShadowsPatternRotation() {
	if (u_softShadowsFilter < 0.5)
		return mat2(1.0, 0.0, 0.0, 1.0);
	vec3 magic = vec3(0.06711056, 0.00583715, 52.9829189);
	float a = 6.2831853 * fract(magic.z * fract(dot(gl_FragCoord.xy, magic.xy)));
	float c = cos(a), s = sin(a);
	return mat2(c, s, -s, c);
}
float softShadowsSampleWeight(vec2 s) {
	return u_softShadowsFilter < 0.5 ? 1.0 : 1.0 - 0.6 * dot(s, s);
}

vec3 CubeMapDirectionToUv(vec3 v, out int faceIdx) {
	vec3 v1 = abs(v);
	float maxV = max(v1.x, max(v1.y, v1.z));
	faceIdx = 0;
	if(maxV == v.x) {
		v1 = -v.zyx;
	}
	else if(maxV == -v.x) {
		v1 = v.zyx * vec3(1, -1, 1);
		faceIdx = 1;
	}
	else if(maxV == v.y) {
		v1 = v.xzy * vec3(1, 1, -1);
		faceIdx = 2;
	}
	else if(maxV == -v.y) {
		v1 = v.xzy * vec3(1, -1, 1);
		faceIdx = 3;
	}
	else if(maxV == v.z) {
		v1 = v.xyz * vec3(1, -1, -1);
		faceIdx = 4;
	}
	else { //if(maxV == -v.z) {
		v1 = v.xyz * vec3(-1, -1, 1);
		faceIdx = 5;
	}
	v1.xy /= -v1.z;
	return v1;
}

//shadowRect defines where one face of this light is within the map atlas:
//  (offsetX, offsetY, ?, size)     (all from 0..1)
//lightVec is world-space vector from the light origin to the fragment being considered
//returns positive distance along face normal of cube map (i.e. along coordinate where lightVec has maximum absolute value)
float ShadowAtlasForVector(in sampler2D shadowMapTexture, vec4 shadowRect, vec3 lightVec) {
	int faceIdx;
	vec3 v1 = CubeMapDirectionToUv(lightVec, faceIdx);
	vec2 texSize = textureSize(shadowMapTexture, 0);
	vec2 shadow2d = (v1.xy * .5 + vec2(.5) ) * shadowRect.ww + shadowRect.xy;
	shadow2d.x += (shadowRect.w + 1./texSize.x) * faceIdx;
	float d = textureLod(shadowMapTexture, shadow2d, 0).r;
	return 1 / (1 - d);
}
#if TDM_allow_ARB_texture_gather
vec4 ShadowAtlasForVector4(in sampler2D shadowMapTexture, vec4 shadowRect, vec3 lightVec, out vec4 sampleWeights) {
	int faceIdx;
	vec3 v1 = CubeMapDirectionToUv(lightVec, faceIdx);
	vec2 texSize = textureSize(shadowMapTexture, 0);
	vec2 shadow2d = (v1.xy * .5 + vec2(.5) ) * shadowRect.ww + shadowRect.xy;
	shadow2d.x += (shadowRect.w + 1./texSize.x) * faceIdx;
#if GL_ARB_texture_gather
	vec4 d = textureGather(shadowMapTexture, shadow2d);
#else
	vec4 d = textureLod(shadowMapTexture, shadow2d, 0).rrrr;
#endif
	vec2 wgt = fract(shadow2d * texSize - 0.5);
	vec2 mwgt = vec2(1) - wgt;
	sampleWeights = vec4(mwgt.x, wgt.x, wgt.x, mwgt.x) * vec4(wgt.y, wgt.y, mwgt.y, mwgt.y);
	return vec4(1) / (vec4(1) - d);
}
#endif

// Blockers are split in two layers by the size of their penumbra: near ones (small penumbra: an apple, a bowl) and far ones (large
// penumbra: a beam near the light). Each layer is filtered with its own radius, and the shadows ADD UP: the dark parts of both
// penumbras make the result darker, nothing is lightened by the other layer (no min, no gating by detection).
// 0 = every second tap goes to the far layer, the others to the near one (same cost as one pass, about half of the taps per layer)
// 1 = both layers use all taps (twice the cost, less noise)
#define SOFT_SHADOWS_LAYER_FULL_TAPS 1
// How the two layers are combined (occN, occF = share of the taps hidden by near / far blockers, 0..1):
// 0 = occN + occF (clamped)            : darkness of both penumbras adds up
// 1 = 1 - (1 - occN) * (1 - occF)      : same, but smooth at the top (no plateau where the sum reaches 1)
// 2 = two light passes: near pass 70%, far pass 30% brightness, added up (a layer which sees no blockers does not take its share).
//     The result is a blend, never darker than the darker of the two layers.
//     (the weights are applied only to the layers which see blockers)
// 3 = two light passes of 50%: pass 1 = every blocker as a hard shadow (central tap), pass 2 = soft filter with the radius of the
//     CLOSE blockers (blurTight). Uses its own loop: the layers above are not computed.
// 4 = two light passes: pass 1 (55%) shades only the UMBRA, hard: the area where every tap of the tight filter (radius of the close
//     blockers) is blocked; pass 2 (45%) is the full penumbra: soft filter with the wide radius (largest penumbras).
#define SOFT_SHADOWS_LAYER_COMBINE 4
// Umbra edge softness (mode 4): the umbra mask is a box/disc blur of the "blocked" taps. UMBRA_RADIUS = radius relative to the tight
// filter (1 = as before, 1.5 = softer), UMBRA_EDGE_LO = share of blocked taps where the mask starts (lower = wider edge; 0.8 = sharp)
#define SOFT_SHADOWS_UMBRA_RADIUS 1.5
// Depth tolerance of the taps of the umbra / penumbra filters (mode 4), relative to the error margin of the central tap. Taps are spread over
// a disk, so on a tilted thin receiver (a feather which is its own caster) they land on its own surface at a different depth: shadow acne.
// Higher = less acne, but shadows right under a caster (contact) get a bit lighter. 1 = no extra tolerance
#define SOFT_SHADOWS_TAP_BIAS 2.0
#define SOFT_SHADOWS_UMBRA_EDGE_LO 0.3
// Penumbra pass (mode 4): PENUMBRA_WEIGHT = share of the light of the penumbra pass (the umbra pass gets the rest), which is also the darkness
// the penumbra alone can reach; PENUMBRA_RADIUS = radius of the penumbra pass relative to the wide estimate (higher = wider penumbra)
#define SOFT_SHADOWS_PENUMBRA_WEIGHT 0.6
#define SOFT_SHADOWS_PENUMBRA_RADIUS 1.3
// The same two rules as the stencil soft shadows (SSABSS) use for overlapping casters:
// PENUMBRA_MIN_NARROW 1: the penumbra pass is the darker of the wide filter and the narrow (tight) filter, so a close caster never
//   gets lighter because of the wide penumbra of a far one (stencil: result = min(wide, narrow))
// HARD_MAX_LIT: a pixel inside the HARD shadow of any caster (the central tap) is never brighter than this, whatever the blur says
//   (stencil: SSABSS_SHADOWED_MAX_LIT = 0.6). 1.0 = no limit
#define SOFT_SHADOWS_PENUMBRA_MIN_NARROW 1
#define SOFT_SHADOWS_HARD_MAX_LIT 0.6
// r_shadowMapDebug 6: (lit by the far layer, lit by the near layer, 1 where the layers have clearly different sizes)
vec3 g_penumbraDebug = vec3(1.0, 1.0, 0.0);

// shadow map tap of the soft shadow filter: returns 0 if the tap is lit, otherwise the penumbra size (as angle) of the blocker which hides it
float softShadowTapBlocker(
	sampler2D shadowMap, vec4 shadowRect, vec3 L, vec3 orthoAxisX, vec3 orthoAxisY, vec2 sp, float radius,
	vec3 worldNormal, float lightFallAngle, float centerFragZ, float secFallAngle, float errorMargin,
	float softRadius, float lightDist, float minBlurRel, float searchAngle
) {
	vec3 perturbedLightDir = normalize(L + radius * (sp.x * orthoAxisX + sp.y * orthoAxisY));
	float dotDpL = max(max(abs(perturbedLightDir.x), abs(perturbedLightDir.y)), abs(perturbedLightDir.z));
	float distCoeff = lightFallAngle / max(-dot(worldNormal, perturbedLightDir), 1e-3) * (dotDpL * secFallAngle);
	float fragZ = centerFragZ * distCoeff;
	float blockerZ = ShadowAtlasForVector(shadowMap, shadowRect, perturbedLightDir);
	if (blockerZ >= fragZ - errorMargin)
		return 0.0;
	return clamp(softShadowBlurAngle(softRadius, max(fragZ - blockerZ, 0.0), blockerZ, lightDist), minBlurRel, searchAngle);
}

float computeShadowMapCoefficient(
	vec3 worldFromLight, vec3 worldNormal,
	sampler2D shadowMap, vec4 shadowRect,
	int softQuality, float softRadius, bool shadowMapCullFrontHack
) {
	float capRadius = softRadius * SOFT_SHADOWS_RADIUS_SCALE;
	softRadius *= u_lightRadiusScale;
	float shadowMapResolution = (textureSize(shadowMap, 0).x * shadowRect.w);

	//get unit direction from light to current fragment
	vec3 L = normalize(worldFromLight);
	//find maximum absolute coordinate in light vector
	vec3 absL = abs(worldFromLight);
	float maxAbsL = max(absL.x, max(absL.y, absL.z));

	//note: using different normal affects near-tangent lighting greatly
	float lightFallAngle = -dot(worldNormal, L);

	//note: choosing normal and how to cap angles is the hardest question for now
	//this has large effect on near-tangent surfaces (mostly the curved ones)
#ifdef SHADOWMAP_NO_FALL_ANGLE_LIMITER
	//thin alpha-tested casters: the receiver can be the caster itself, angle must not zero the light
	float fallAngleLimiter = 1.0;
#else
	float fallAngleLimiter = smoothstep(0.01, 0.05, lightFallAngle);
#endif
	//some very generic error estimation...
	float errorMargin = 5.0 * maxAbsL / ( shadowMapResolution * max(lightFallAngle, 0.1) );
	if (shadowMapCullFrontHack)
	   errorMargin *= -g_shadowMapCullFrontMargin;

	//process central shadow sample
	float centerFragZ = maxAbsL;
#if STGATILOV_USEGATHER && defined(GL_ARB_texture_gather)
	vec4 wgt;
	vec4 centerBlockerZ4 = ShadowAtlasForVector4(shadowMap, shadowRect, L, wgt);
	float lit = dot(wgt, step(centerFragZ - errorMargin, centerBlockerZ4));
	float centerBlockerZ = min(min(centerBlockerZ4.x, centerBlockerZ4.y), min(centerBlockerZ4.z, centerBlockerZ4.w));
#else
	float centerBlockerZ = ShadowAtlasForVector(shadowMap, shadowRect, L);
	float lit = float(centerBlockerZ >= centerFragZ - errorMargin);
#endif
	if (softQuality == 0)
		return lit * fallAngleLimiter;

	float lightDist = max(length(worldFromLight), 1e-4);
	//this is (1 / cos(phi)), where phi is angle between light direction and normal of the pierced cube face
	float secFallAngle = lightDist / maxAbsL;
	//find two unit directions orthogonal to light direction
	vec3 nonCollinear = vec3(1, 0, 0);
	if (absL.x == maxAbsL)
		nonCollinear = vec3(0, 1, 0);
	vec3 orthoAxisX = normalize(cross(L, nonCollinear));
	vec3 orthoAxisY = cross(L, orthoAxisX);

	//search for blockers in a cone with rather large angle
	float searchAngle = max(max(0.03 * capRadius, u_shadowMapMinAngle), 1e-5);    //TODO: this option is probably very important
	float minBlurInShadowPixels = max(u_shadowMapMinBlurTexels, 1.0);
	float minBlurRel = minBlurInShadowPixels / max(secFallAngle * shadowMapResolution, 1.0);

	mat2 patternRot = softShadowsPatternRotation();
	float sumW = 0.0;
	float sumWU = 0.0;
	float sumWUTight = 0.0;
	float sumWU3 = 0.0;
	float sumWU4 = 0.0;
	float sumWInv2 = 0.0;
	float sumWInv3 = 0.0;
	float uMax = 0.0;
	float uMin = 1.0;
	int blockerCnt = 0;

	if (centerBlockerZ < centerFragZ - errorMargin) {
		float b = min(softShadowBlurAngle(softRadius, max(centerFragZ - centerBlockerZ, 0.0), centerBlockerZ, lightDist), searchAngle);
		float u = b / searchAngle;
		float u3 = u * u * u;
		float uSafe = max(u, 0.02);
		float invU = 1.0 / uSafe;
		float invU2 = invU * invU;
		sumW += 1.0;
		sumWU += u;
		sumWUTight += uSafe;
		sumWU3 += u3;
		sumWU4 += u3 * u;
		sumWInv2 += invU2;
		sumWInv3 += invU2 * invU;
		uMax = max(uMax, u);
		uMin = min(uMin, uSafe);
		blockerCnt++;
	}

	// Dedicated near-field ring around minBlurRel so close blockers never slip between outer rings
	if (softQuality >= 4) {
		float nearSearch = min(0.85 * minBlurRel, searchAngle);
		for (int k = 0; k < 4; k++) {
			float ang = 1.5707963 * float(k);
			vec2 sp = patternRot * vec2(cos(ang), sin(ang));
			vec3 perturbedLightDir = normalize(L + nearSearch * (sp.x * orthoAxisX + sp.y * orthoAxisY));
			float blockerZ = ShadowAtlasForVector(shadowMap, shadowRect, perturbedLightDir);
			float dotDpL = max(max(abs(perturbedLightDir.x), abs(perturbedLightDir.y)), abs(perturbedLightDir.z));
			float distCoeff = lightFallAngle / max(-dot(worldNormal, perturbedLightDir), 1e-3) * (dotDpL * secFallAngle);
			float fragZ = centerFragZ * distCoeff;
			if (blockerZ < fragZ - errorMargin) {
				float b = min(softShadowBlurAngle(softRadius, max(fragZ - blockerZ, 0.0), blockerZ, lightDist), searchAngle);
				float u = b / searchAngle;
				float u3 = u * u * u;
				float uSafe = max(u, 0.02);
				float invU = 1.0 / uSafe;
				float invU2 = invU * invU;
				sumW += 1.0;
				sumWU += u;
				sumWUTight += uSafe;
				sumWU3 += u3;
				sumWU4 += u3 * u;
				sumWInv2 += invU2;
				sumWInv3 += invU2 * invU;
				uMax = max(uMax, u);
				uMin = min(uMin, uSafe);
				blockerCnt++;
			}
		}
	}

	for (int i = 0; i < softQuality; i++) {
		vec2 s = softShadowsDiskSample(u_softShadowsDiskMaps, i, softQuality);
		// Quadratically concentrate blocker search samples toward the center while still reaching searchAngle at rim
		vec2 sp = (patternRot * s) * length(s);
		float sampleWeight = softShadowsSampleWeight(s);
		vec3 perturbedLightDir = normalize(L + searchAngle * (sp.x * orthoAxisX + sp.y * orthoAxisY));
		float blockerZ = ShadowAtlasForVector(shadowMap, shadowRect, perturbedLightDir);
		float dotDpL = max(max(abs(perturbedLightDir.x), abs(perturbedLightDir.y)), abs(perturbedLightDir.z));
		float distCoeff = lightFallAngle / max(-dot(worldNormal, perturbedLightDir), 1e-3) * (dotDpL * secFallAngle);
		float fragZ = centerFragZ * distCoeff;
		//note: only things which may potentially occlude are accumulated
		if (blockerZ < fragZ - errorMargin) {
			float b = min(softShadowBlurAngle(softRadius, max(fragZ - blockerZ, 0.0), blockerZ, lightDist), searchAngle);
			float u = b / searchAngle;
			float u3 = u * u * u;
			float uSafe = max(u, 0.02);
			float invU = 1.0 / uSafe;
			float invU2 = invU * invU;
			sumW += sampleWeight;
			sumWU += sampleWeight * u;
			sumWUTight += sampleWeight * uSafe;
			sumWU3 += sampleWeight * u3;
			sumWU4 += sampleWeight * u3 * u;
			sumWInv2 += sampleWeight * invU2;
			sumWInv3 += sampleWeight * invU2 * invU;
			uMax = max(uMax, u);
			uMin = min(uMin, uSafe);
			blockerCnt++;
		}
	}
	//shortcut: no blockers in search angle => fully lit
	if (blockerCnt == 0)
		return fallAngleLimiter;

	// Second, small search cone for near blockers. A near blocker (an apple, a bowl) has a small penumbra, and its shadow
	// is much smaller than the large cone above: a few sparse taps of the large cone often miss it, so the tight blur
	// estimate (uMin, uTight) jumped between "found it" and "did not", and the near shadow was cut off sharply inside the
	// wide penumbra of a distant caster. Only pixels which have a blocker anyway pay for it.
	if (softQuality >= 4) {
		float nearConeAngle = max(0.2 * searchAngle, 2.0 * minBlurRel);
		nearConeAngle = min(nearConeAngle, searchAngle);
		int nearTaps = max(4, softQuality / 2);
		for (int i = 0; i < nearTaps; i++) {
			vec2 s = softShadowsDiskSample(u_softShadowsDiskMaps, i, nearTaps);
			vec2 sp = (patternRot * s) * length(s);
			float sampleWeight = softShadowsSampleWeight(s);
			vec3 perturbedLightDir = normalize(L + nearConeAngle * (sp.x * orthoAxisX + sp.y * orthoAxisY));
			float blockerZ = ShadowAtlasForVector(shadowMap, shadowRect, perturbedLightDir);
			float dotDpL = max(max(abs(perturbedLightDir.x), abs(perturbedLightDir.y)), abs(perturbedLightDir.z));
			float distCoeff = lightFallAngle / max(-dot(worldNormal, perturbedLightDir), 1e-3) * (dotDpL * secFallAngle);
			float fragZ = centerFragZ * distCoeff;
			if (blockerZ < fragZ - errorMargin) {
				float b = min(softShadowBlurAngle(softRadius, max(fragZ - blockerZ, 0.0), blockerZ, lightDist), searchAngle);
				float u = b / searchAngle;
				float u3 = u * u * u;
				float uSafe = max(u, 0.02);
				float invU = 1.0 / uSafe;
				float invU2 = invU * invU;
				sumW += sampleWeight;
				sumWU += sampleWeight * u;
				sumWUTight += sampleWeight * uSafe;
				sumWU3 += sampleWeight * u3;
				sumWU4 += sampleWeight * u3 * u;
				sumWInv2 += sampleWeight * invU2;
				sumWInv3 += sampleWeight * invU2 * invU;
				uMax = max(uMax, u);
				uMin = min(uMin, uSafe);
				blockerCnt++;
			}
		}
	}

	float m3 = 0.02 * uMax * uMax * uMax;
	float uWide = (m3 * sumWU + sumWU4) / max(m3 * sumW + sumWU3, 1e-12);
	float n3 = uMin * uMin * uMin;
	float uTight = (0.02 * sumWUTight + n3 * sumWInv2) / max(0.02 * sumW + n3 * sumWInv3, 1e-12);
	float blurWide = max(uWide * searchAngle, minBlurRel);
	float blurTight = max(uTight * searchAngle, minBlurRel);

#if SOFT_SHADOWS_LAYER_COMBINE == 4
	{
		float occTight = 0.0;
		float occWide = 0.0;
		float wSum = 0.25;
		if (centerBlockerZ < centerFragZ - errorMargin) {
			occTight += 0.25;
			occWide += 0.25;
		}
		for (int i = 0; i < softQuality; i++) {
			vec2 s = softShadowsDiskSample(u_softShadowsDiskMaps, i, softQuality);
			vec2 sp = patternRot * s;
			float sampleWeight = softShadowsSampleWeight(s);
			float bT = softShadowTapBlocker(
				shadowMap, shadowRect, L, orthoAxisX, orthoAxisY, sp, blurTight * SOFT_SHADOWS_UMBRA_RADIUS,
				worldNormal, lightFallAngle, centerFragZ, secFallAngle, errorMargin * (errorMargin > 0.0 ? SOFT_SHADOWS_TAP_BIAS : 1.0 / SOFT_SHADOWS_TAP_BIAS), softRadius, lightDist, minBlurRel, searchAngle
			);
			float bW = softShadowTapBlocker(
				shadowMap, shadowRect, L, orthoAxisX, orthoAxisY, sp, max(blurWide, blurTight) * SOFT_SHADOWS_PENUMBRA_RADIUS,
				worldNormal, lightFallAngle, centerFragZ, secFallAngle, errorMargin * (errorMargin > 0.0 ? SOFT_SHADOWS_TAP_BIAS : 1.0 / SOFT_SHADOWS_TAP_BIAS), softRadius, lightDist, minBlurRel, searchAngle
			);
			wSum += sampleWeight;
			if (bT > 0.0)
				occTight += sampleWeight;
			if (bW > 0.0)
				occWide += sampleWeight;
		}
		float umbra = smoothstep(SOFT_SHADOWS_UMBRA_EDGE_LO, 0.98, occTight / max(wSum, 1e-4));
		float litWide = 1.0 - occWide / max(wSum, 1e-4);
#if SOFT_SHADOWS_PENUMBRA_MIN_NARROW
		litWide = min(litWide, 1.0 - occTight / max(wSum, 1e-4));
#endif
		g_penumbraDebug = vec3(1.0 - umbra, litWide, 0.0);
		float result = clamp((1.0 - SOFT_SHADOWS_PENUMBRA_WEIGHT) * (1.0 - umbra) + SOFT_SHADOWS_PENUMBRA_WEIGHT * litWide, 0.0, 1.0);
		if (lit < 0.5)
			result = min(result, SOFT_SHADOWS_HARD_MAX_LIT);
		return result * fallAngleLimiter;
	}
#endif
#if SOFT_SHADOWS_LAYER_COMBINE == 3
	{
		float occSoft = 0.0;
		float wSoft = 0.25;
		if (centerBlockerZ < centerFragZ - errorMargin)
			occSoft += 0.25;
		for (int i = 0; i < softQuality; i++) {
			vec2 s = softShadowsDiskSample(u_softShadowsDiskMaps, i, softQuality);
			vec2 sp = patternRot * s;
			float sampleWeight = softShadowsSampleWeight(s);
			float b = softShadowTapBlocker(
				shadowMap, shadowRect, L, orthoAxisX, orthoAxisY, sp, blurTight,
				worldNormal, lightFallAngle, centerFragZ, secFallAngle, errorMargin, softRadius, lightDist, minBlurRel, searchAngle
			);
			wSoft += sampleWeight;
			if (b > 0.0)
				occSoft += sampleWeight;
		}
		float litSoft = 1.0 - occSoft / max(wSoft, 1e-4);
		g_penumbraDebug = vec3(lit, litSoft, 0.0);
		return clamp(0.5 * lit + 0.5 * litSoft, 0.0, 1.0) * fallAngleLimiter;
	}
#endif

	// Two layers, filtered separately, occlusions added up:
	//  far layer: radius blurWide (estimate from the largest penumbras), counts the taps hit by blockers with a large penumbra
	//  near layer: radius blurTight (estimate from the smallest penumbras), counts the taps hit by blockers with a small penumbra
	// Which layer a blocker belongs to is a smooth function of its penumbra size relative to the geometric mean of both radii.
	// With one population of blockers both radii are alike and the two shares of the taps just add up to an ordinary filter,
	// so there is no switch between "one layer" and "two layers" anywhere (a detection-based switch gave seams and leaks).
	float blurFar = max(blurWide, blurTight);
	float blurNear = blurTight;
	float splitBlur = sqrt(blurNear * blurFar);
	float occFar = 0.0;
	float occNear = 0.0;
	float wFar = 0.0;
	float wNear = 0.0;

	// center sample belongs to both layers
	const float centerWeight = 0.25;
	if (centerBlockerZ < centerFragZ - errorMargin) {
		float bC = clamp(softShadowBlurAngle(softRadius, max(centerFragZ - centerBlockerZ, 0.0), centerBlockerZ, lightDist), minBlurRel, searchAngle);
		float farShare = smoothstep(0.7 * splitBlur, 1.4 * splitBlur, bC);
		occFar += centerWeight * farShare;
		occNear += centerWeight * (1.0 - farShare);
	}
	wFar += centerWeight;
	wNear += centerWeight;

	for (int i = 0; i < softQuality; i++) {
		vec2 s = softShadowsDiskSample(u_softShadowsDiskMaps, i, softQuality);
		vec2 sp = patternRot * s;
		float sampleWeight = softShadowsSampleWeight(s);
#if SOFT_SHADOWS_LAYER_FULL_TAPS
		bool doFar = true;
		bool doNear = true;
#else
		bool doFar = (i & 1) == 0;
		bool doNear = !doFar;
#endif
		if (doFar) {
			float b = softShadowTapBlocker(
				shadowMap, shadowRect, L, orthoAxisX, orthoAxisY, sp, blurFar,
				worldNormal, lightFallAngle, centerFragZ, secFallAngle, errorMargin, softRadius, lightDist, minBlurRel, searchAngle
			);
			wFar += sampleWeight;
			if (b > 0.0)
				occFar += sampleWeight * smoothstep(0.7 * splitBlur, 1.4 * splitBlur, b);
		}
		if (doNear) {
			float b = softShadowTapBlocker(
				shadowMap, shadowRect, L, orthoAxisX, orthoAxisY, sp, blurNear,
				worldNormal, lightFallAngle, centerFragZ, secFallAngle, errorMargin, softRadius, lightDist, minBlurRel, searchAngle
			);
			wNear += sampleWeight;
			if (b > 0.0)
				occNear += sampleWeight * (1.0 - smoothstep(0.7 * splitBlur, 1.4 * splitBlur, b));
		}
	}
	float occFarRel = occFar / max(wFar, 1e-4);
	float occNearRel = occNear / max(wNear, 1e-4);
	g_penumbraDebug = vec3(1.0 - occFarRel, 1.0 - occNearRel, smoothstep(0.25, 0.6, 1.0 - blurNear / max(blurFar, 1e-6)));
#if SOFT_SHADOWS_LAYER_COMBINE == 0
	float dark = occFarRel + occNearRel;
#elif SOFT_SHADOWS_LAYER_COMBINE == 1
	float dark = 1.0 - (1.0 - occFarRel) * (1.0 - occNearRel);
#else
	// pass 1: near blockers at 70% of the light, pass 2: far blockers at 30% of the light; lit = 0.7 * litNear + 0.3 * litFar.
	// A layer without any blocker in its taps gives its share to the other one, otherwise a lone shadow would stay 30% / 70% lit.
	float presN = min(1.0, 8.0 * occNearRel);
	float presF = min(1.0, 8.0 * occFarRel);
	float wN = 0.7 * presN;
	float wF = 0.3 * presF;
	float dark = (wN * occNearRel + wF * occFarRel) / max(wN + wF, 1e-4);
#endif
	return clamp(1.0 - dark, 0.0, 1.0) * fallAngleLimiter;
}


// Mask pass of the screen-space soft shadows (r_shadowMapScreenSoft): the HARD shadow of the shadow map (bilinear over the 2x2 gather,
// so it is smooth at the texel level) and the mean distance (world units, along the light ray) from the receiver to the blockers found
// in the search cone, -1 if there are none. The penumbra itself is made later by the screen-space filter shared with the soft stencil shadows.
// returns (lit 0..1, blocker gap or -1)
vec2 computeShadowMapHardAndGap(
	vec3 worldFromLight, vec3 worldNormal,
	sampler2D shadowMap, vec4 shadowRect,
	int softQuality, float softRadius, bool shadowMapCullFrontHack
) {
	float capRadius = softRadius * SOFT_SHADOWS_RADIUS_SCALE;
	float shadowMapResolution = (textureSize(shadowMap, 0).x * shadowRect.w);

	vec3 L = normalize(worldFromLight);
	vec3 absL = abs(worldFromLight);
	float maxAbsL = max(absL.x, max(absL.y, absL.z));
	float lightFallAngle = -dot(worldNormal, L);
#ifdef SHADOWMAP_NO_FALL_ANGLE_LIMITER
	float fallAngleLimiter = 1.0;
#else
	float fallAngleLimiter = smoothstep(0.01, 0.05, lightFallAngle);
#endif
	float errorMargin = 5.0 * maxAbsL / ( shadowMapResolution * max(lightFallAngle, 0.1) );
	if (shadowMapCullFrontHack)
		errorMargin *= -g_shadowMapCullFrontMargin;

	float centerFragZ = maxAbsL;
#if STGATILOV_USEGATHER && defined(GL_ARB_texture_gather)
	vec4 wgt;
	vec4 centerBlockerZ4 = ShadowAtlasForVector4(shadowMap, shadowRect, L, wgt);
	float lit = dot(wgt, step(centerFragZ - errorMargin, centerBlockerZ4));
	float centerBlockerZ = min(min(centerBlockerZ4.x, centerBlockerZ4.y), min(centerBlockerZ4.z, centerBlockerZ4.w));
#else
	float centerBlockerZ = ShadowAtlasForVector(shadowMap, shadowRect, L);
	float lit = float(centerBlockerZ >= centerFragZ - errorMargin);
#endif
	float lightDist = max(length(worldFromLight), 1e-4);
	float secFallAngle = lightDist / maxAbsL;

	float sumGap = 0.0;
	float cnt = 0.0;
	if (centerBlockerZ < centerFragZ - errorMargin) {
		sumGap += (centerFragZ - centerBlockerZ) * secFallAngle;
		cnt += 1.0;
	}
	if (softQuality > 0) {
		vec3 nonCollinear = vec3(1, 0, 0);
		if (absL.x == maxAbsL)
			nonCollinear = vec3(0, 1, 0);
		vec3 orthoAxisX = normalize(cross(L, nonCollinear));
		vec3 orthoAxisY = cross(L, orthoAxisX);
		// a lit pixel whose search finds no blocker gets no penumbra at all, so the search must reach as far as the widest penumbra
		float searchAngle = max(max(0.03 * capRadius * (u_shadowMapSearchScale > 0.0 ? u_shadowMapSearchScale : 1.0), u_shadowMapMinAngle), 1e-5);
		mat2 patternRot = softShadowsPatternRotation();
		for (int i = 0; i < softQuality; i++) {
			vec2 s = softShadowsDiskSample(u_softShadowsDiskMaps, i, softQuality);
			vec2 sp = (patternRot * s) * length(s);
			vec3 perturbedLightDir = normalize(L + searchAngle * (sp.x * orthoAxisX + sp.y * orthoAxisY));
			float blockerZ = ShadowAtlasForVector(shadowMap, shadowRect, perturbedLightDir);
			float dotDpL = max(max(abs(perturbedLightDir.x), abs(perturbedLightDir.y)), abs(perturbedLightDir.z));
			float distCoeff = lightFallAngle / max(-dot(worldNormal, perturbedLightDir), 1e-3) * (dotDpL * secFallAngle);
			float fragZ = centerFragZ * distCoeff;
			if (blockerZ < fragZ - errorMargin) {
				sumGap += max(fragZ - blockerZ, 0.0) * secFallAngle;
				cnt += 1.0;
			}
		}
	}
	float gap = cnt > 0.0 ? sumGap / cnt : -1.0;
	return vec2(lit * fallAngleLimiter, gap);
}


// Debug helper: describes the decision of the central shadow map sample (no soft shadows).
// x: 0 = shadowed, 1 = lit, 2 = lit because the shadow map texel is empty (nothing was rendered there), 3 = lit, but within the error margin band (ambiguous)
// y: absolute value of error margin, in shadow map texels
vec2 debugShadowMapCenter(
	vec3 worldFromLight, vec3 worldNormal,
	sampler2D shadowMap, vec4 shadowRect, bool shadowMapCullFrontHack
) {
	float shadowMapResolution = (textureSize(shadowMap, 0).x * shadowRect.w);
	vec3 L = normalize(worldFromLight);
	vec3 absL = abs(worldFromLight);
	float maxAbsL = max(absL.x, max(absL.y, absL.z));
	float lightFallAngle = -dot(worldNormal, L);
	float errorMargin = 5.0 * maxAbsL / ( shadowMapResolution * max(lightFallAngle, 0.1) );
	if (shadowMapCullFrontHack)
		errorMargin *= -g_shadowMapCullFrontMargin;
	float fragZ = maxAbsL;
	float blockerZ = ShadowAtlasForVector(shadowMap, shadowRect, L);
	float marginTexels = abs(errorMargin) * shadowMapResolution / maxAbsL;
	float state;
	if (blockerZ < fragZ - errorMargin)
		state = 0.0;
	else if (blockerZ > 1e6)
		state = 2.0;
	else if (abs(blockerZ - (fragZ - errorMargin)) < 0.5 * abs(errorMargin))
		state = 3.0;
	else
		state = 1.0;
	return vec2(state, marginTexels);
}