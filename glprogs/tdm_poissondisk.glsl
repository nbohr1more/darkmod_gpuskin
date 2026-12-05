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

#define SOFT_SHADOWS_SAMPLES_COUNT 150

uniform vec2 u_softShadowsSamples[SOFT_SHADOWS_SAMPLES_COUNT];

// r_softShadowsDisk: how the sample disk of the soft shadow filters is made. The cvar is resolved on the CPU for every user of the disk:
// 0 = the precomputed Poisson disk above, 1 = golden angle (Vogel) disk generated here: every prefix of its samples is evenly spread,
// so any smaller sample count (adaptive counts, near blocker taps) still covers the disk evenly
uniform int u_softShadowsDiskMaps;		// shadow map filters (tdm_shadowmaps.glsl)
uniform int u_softShadowsDiskStencil;	// SSABSS filter (tdm_shadowstencilsoft.glsl): stencil shadows and the screen-space soft shadow maps
uniform float u_softShadowsDiskMinNarrowR2;	// Poisson disk: squared radius of the SSABSS_MIN_NARROW_SAMPLES-th innermost sample (the Poisson disk is not ordered by radius)

// sample i of count samples in the unit disk
vec2 softShadowsDiskSample(int mode, int i, int count) {
	if (mode == 0)
		return u_softShadowsSamples[i];
	float r = sqrt((float(i) + 0.5) / float(max(count, 1)));
	float a = float(i) * 2.39996323;
	return r * vec2(cos(a), sin(a));
}
