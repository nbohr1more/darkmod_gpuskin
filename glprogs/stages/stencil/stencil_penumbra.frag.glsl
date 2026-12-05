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

// Blocker pre-pass for soft stencil shadows (r_shadows 1):
// for every pixel in the light scissor, searches blockers in the depth buffer (screen-space) and stores the distance from the receiver
// to the nearest (R) and farthest (G) blocker found, -1 if none. Every pixel uses its own noise, so the taps of neighbouring pixels
// cover the ray towards the light much more densely together; the interaction shader merges the results of a small neighbourhood.

uniform float u_lightRadiusScale;	// declared in tdm_shadowmaps.glsl for the interaction shader; the filter code included below refers to it (unused here)
#pragma tdm_include "tdm_utils.glsl"
#pragma tdm_include "tdm_shadowstencilsoft.glsl"

in vec2 var_TexCoord;
out vec4 FragColor;

uniform sampler2D u_depthTexture;
uniform mat4 u_projectionMatrix;
uniform vec3 u_lightPosView;	// light origin in view space
uniform float u_softRadius;
uniform int u_softQuality;
uniform sampler2D u_silhouetteTexture;	// R = nearest, G = farthest silhouette edge distance from the light (>= 5e4: none), from stencil_sdist
uniform int u_useSilhouette;
uniform int u_silhouetteDiv;
uniform sampler2D u_silhouetteSmooth;	// xyz = (far distance * mask, near distance * mask, mask), blurred: the mean over the boundary pixels nearby
uniform int u_useSmooth;
uniform float u_closeDist;	// r_softShadowsSilhouetteCloseDist: camera distance up to which the data of the nearest boundary is preferred to the mean field (0 = always the mean field)
uniform float u_closeDiff;	// r_softShadowsSilhouetteCloseDiff: log ratio of the gaps of the mean field and of the nearest boundary from which another penumbra counts as nearby
uniform float u_closePx;	// r_softShadowsSilhouetteClosePx: pixels from the nearest boundary within which the halo of its blocker may traverse another penumbra
uniform float u_silhouetteJitterTail;	// r_softShadowsSilhouetteJitterTail: exponent of the power law falloff of the number of jittered lookups with the distance from the boundary (0 = none)
uniform float u_silhouetteJitterNear;	// r_softShadowsSilhouetteJitterNear: distance in pixels where the number of lookups has fallen to 2^-tail
uniform float u_silhouetteJitter;	// r_softShadowsSilhouetteJitter: radius in pixels of the noise jittered lookup of neighbouring blockers (0 = off)

void main() {
	vec2 texSize = vec2(textureSize(u_depthTexture, 0));
	vec2 pixSize = vec2(1.0) / texSize;
	vec2 uv = gl_FragCoord.xy * pixSize;
	float depth = texelFetch(u_depthTexture, ivec2(gl_FragCoord.xy), 0).r;

	if (depth >= 1.0) {
		FragColor = vec4(-1.0, -1.0, 0.0, 1.0);
		return;
	}

	vec3 P_v = viewPosFromUvDepth(u_projectionMatrix, uv, depth);
	// geometric normal from depth derivatives (the interaction shader uses interpolated vertex normal, which is not available here)
	vec3 N_v = cross(dFdx(P_v), dFdy(P_v));
	float nLen = length(N_v);
	N_v = nLen > 1e-8 ? N_v / nLen : normalize(-P_v);
	if (dot(N_v, -P_v) < 0.0)
		N_v = -N_v;

	vec3 toLight = u_lightPosView - P_v;
	float rawLightDist = max(length(toLight), 1e-3);
	vec3 L_dir = toLight / rawLightDist;

	// the same noise as in the interaction shader
	float ign2 = interleavedGradientNoise(gl_FragCoord.xy + vec2(5.588238, 5.588238));
	float lightRadius = u_softRadius * SSABSS_RADIUS_SCALE;
	float maxSearchDist = min(52.0, rawLightDist * 0.75);
	int blockerSteps = u_ssabssBlockerSteps > 0.0 ? clamp(int(u_ssabssBlockerSteps), 1, 32) : clamp(u_softQuality / 3, 4, 8);
	vec2 occ = vec2( -1.0 );
	if ( u_useSilhouette != 0 ) {
		vec4 sd = texelFetch( u_silhouetteTexture, ivec2( gl_FragCoord.xy ) / u_silhouetteDiv, 0 );
		if ( sd.r < 5e4 ) {
			// the blocker is the silhouette edge: its distance from the light is known, the gap is the rest of the way to the receiver
			float gapNear = rawLightDist - sd.g;
			float gapFar = rawLightDist - sd.r;
			// The flooding gives every pixel the data of the NEAREST boundary, so where a small-gap boundary (apple) is within the reach of the flooding
			// of a large-gap one (wall shadow), the border between their cells cuts the penumbra of the large one. Neighbouring boundaries are looked up
			// at noise jittered positions (each pixel a different one, like the sample rotation of the filter): the farthest blocker found nearby gives the
			// wide penumbra, so the border becomes a stochastic mix over the jitter radius instead of a hard cut.
			// mean blocker distance of the boundary pixels nearby (like the mean blocker depth of the blocker search of shadow maps): continuous, no cells
			bool smoothValid = false;
			if ( u_useSmooth != 0 ) {
				vec3 sm = texelFetch( u_silhouetteSmooth, ivec2( gl_FragCoord.xy ) / u_silhouetteDiv, 0 ).xyz;
				if ( sm.z > 0.02 ) {
					float farSm = rawLightDist - sm.x / sm.z;
					float nearSm = rawLightDist - sm.y / sm.z;
					// weight of the mean field (the centroid of the boundaries nearby): 1 = the mean field, 0 = the data of the nearest boundary (gapNear, gapFar so far).
					// Close to the blocker and the receiver the nearest boundary looks better (the mean field smears boundaries which are far apart on the screen), except where
					// the penumbra of the nearest boundary runs into the penumbra of another one: there the mean field avoids the cell borders. "Runs into" = the mean field differs
					// from the nearest boundary (another boundary with another gap is within the blur radius) and the pixel is more than u_closePx pixels away from the nearest boundary.
					float wC = 1.0;
					if ( u_closeDist > 0.0 ) {
						vec3 B_v = P_v + L_dir * max( gapNear, 0.0 );	// the near blocker
						float camDist = max( length( P_v ), length( B_v ) );
						float close = 1.0 - smoothstep( u_closeDist, 2.0 * u_closeDist, camDist );
						float D = max( abs( log( max( nearSm, 0.05 ) / max( gapNear, 0.05 ) ) ), abs( log( max( farSm, 0.05 ) / max( gapFar, 0.05 ) ) ) );
						float other = smoothstep( u_closeDiff, 2.0 * u_closeDiff, D );
						float d1 = length( vec2( ivec2( gl_FragCoord.xy ) / u_silhouetteDiv ) - sd.ba ) * float( u_silhouetteDiv );
						float deep = smoothstep( u_closePx, 2.0 * u_closePx, d1 );
						wC = 1.0 - close * ( 1.0 - other * deep );
					}
					gapNear = exp( mix( log( max( gapNear, 0.05 ) ), log( max( nearSm, 0.05 ) ), wC ) );
					gapFar = exp( mix( log( max( gapFar, 0.05 ) ), log( max( farSm, 0.05 ) ), wC ) );
					smoothValid = true;
				}
			}
			if ( !smoothValid && u_silhouetteJitter > 0.0 ) {
				ivec2 szS = textureSize( u_silhouetteTexture, 0 );
				ivec2 szD = textureSize( u_depthTexture, 0 );
				float zc = abs( P_v.z );
				float ang0 = 6.2831853 * ign2;
				// The number of lookups falls off with the distance of the pixel from the nearest boundary (the flooded buffer holds the pixel where the data
				// was written) as a power law, keep = (1 + distance / near) ^ -tail: all 8 are made at the boundary, and the tail is long (for tail = 1 the
				// number of lookups summed over the distance grows only like a logarithm), so the jitter is barely noticeable at the largest distance and
				// gets stronger gradually towards the boundary / overlap. Which lookups are dropped is decided by a per pixel noise, so it is a dither and not a hard cut.
				ivec2 sc = ivec2( gl_FragCoord.xy ) / u_silhouetteDiv;
				float distBoundary = length( vec2( sc ) - sd.ba ) * float( u_silhouetteDiv );
				float keep = pow( 1.0 + distBoundary / max( u_silhouetteJitterNear, 1e-3 ), -u_silhouetteJitterTail );
				float ign3 = interleavedGradientNoise( gl_FragCoord.xy + vec2( 17.3, 3.1 ) );
				for ( int i = 0; i < 8; ++i ) {
					if ( fract( ign3 + float( i ) * 0.61803399 ) >= keep )
						continue;	// thinned out
					float rr = u_silhouetteJitter * sqrt( ( float( i ) + 0.5 ) / 8.0 );
					float a = ang0 + float( i ) * 2.39996323;
					ivec2 fp = clamp( ivec2( gl_FragCoord.xy + rr * vec2( cos( a ), sin( a ) ) ), ivec2( 0 ), szD - ivec2( 1 ) );
					float zt = abs( depthToZ( u_projectionMatrix, texelFetch( u_depthTexture, fp, 0 ).r ) );
					if ( abs( zt - zc ) > 0.02 * zc + 0.5 )
						continue;	// another surface
					vec4 st = texelFetch( u_silhouetteTexture, clamp( fp / u_silhouetteDiv, ivec2( 0 ), szS - ivec2( 1 ) ), 0 );
					if ( st.r < 5e4 )
						gapFar = max( gapFar, rawLightDist - st.r );
				}
			}
			if ( gapNear > 0.05 && gapFar > 0.05 )
				occ = vec2( gapNear, gapFar );
			else if ( gapFar > 0.05 )
				occ = vec2( 0.05, gapFar );
		}
	}
	if ( occ.x < 0.0 ) {
		occ = estimateContactBlockerDist(
			u_depthTexture, u_projectionMatrix,
			P_v, N_v, L_dir, rawLightDist,
			lightRadius, maxSearchDist, ign2, blockerSteps,
			0.5 * pixSize, vec2(1.0) - 0.5 * pixSize
		);

	}
	FragColor = vec4(occ, 0.0, 1.0);
}
