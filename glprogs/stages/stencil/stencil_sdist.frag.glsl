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

uniform float u_lightRadiusScale;	// declared in tdm_shadowmaps.glsl for the interaction shader; the included filter code refers to it (unused here)
#pragma tdm_include "tdm_utils.glsl"
#pragma tdm_include "tdm_shadowstencilsoft.glsl"

uniform sampler2D u_depthTexture;
uniform mat4 u_projectionMatrix;
uniform float u_bandPx;	// only fragments this close (in pixels) to the scene surface in depth are used
uniform vec3 u_lightPosView;
uniform float u_selfBiasPx;	// silhouette edges closer than this many pixels to the receiver (measured towards the light) are ignored
uniform int u_div;	// the buffer has 1/u_div of the resolution of the depth texture
uniform float u_reachPx;	// only fragments this close (in pixels of the buffer, along the steepest depth change) to the line where the volume meets the receiver are used (0 = off)

in float v_dist;
out vec4 FragColor;

void main() {
	// derivatives first: they are undefined after a discard
	float zqE = depthToZ( u_projectionMatrix, gl_FragCoord.z );
	vec2 dzq = vec2( dFdx( zqE ), dFdy( zqE ) );
	ivec2 pix = ivec2( gl_FragCoord.xy );
	ivec2 fullPix = pix * u_div + ivec2( u_div / 2 );
	float zs = texelFetch( u_depthTexture, fullPix, 0 ).r;
	if ( zs >= 1.0 )
		discard;
	float zsE = depthToZ( u_projectionMatrix, zs );
	float pixW = abs( zsE ) * 2.0 / ( u_projectionMatrix[1][1] * float( textureSize( u_depthTexture, 0 ).y ) );
	if ( abs( zqE - zsE ) > u_bandPx * pixW + 0.5 )
		discard;
	if ( u_reachPx > 0.0 ) {
		// Only the part of the volume surface which meets the receiver matters: a pixel whose camera ray crosses a side quad in the air
		// between the blocker and the receiver (inside the umbra, or around the blocker) is far from that line, and the quad there belongs
		// to some other silhouette edge. Distance to the line in pixels = depth difference / how fast it changes per pixel.
		ivec2 sz = textureSize( u_depthTexture, 0 );
		float zsx = depthToZ( u_projectionMatrix, texelFetch( u_depthTexture, clamp( fullPix + ivec2( u_div, 0 ), ivec2( 0 ), sz - ivec2( 1 ) ), 0 ).r );
		float zsy = depthToZ( u_projectionMatrix, texelFetch( u_depthTexture, clamp( fullPix + ivec2( 0, u_div ), ivec2( 0 ), sz - ivec2( 1 ) ), 0 ).r );
		vec2 dzs = vec2( zsx - zsE, zsy - zsE );
		float pixB = pixW * float( u_div );
		// a jump of the scene depth (edge of an object) is not a slope of the receiver
		if ( abs( dzs.x ) > 8.0 * pixB ) dzs.x = 0.0;
		if ( abs( dzs.y ) > 8.0 * pixB ) dzs.y = 0.0;
		float slope = length( dzq - dzs );
		float distPx = abs( zqE - zsE ) / max( slope, 1e-6 );
		// quads (almost) parallel to the receiver: the depth difference itself is tiny
		if ( distPx > u_reachPx && abs( zqE - zsE ) > 0.75 * pixB )
			discard;
	}
	// silhouette edges of the receiver's own surface (or just in front of it) are no blockers: they would make the penumbra almost hard
	vec2 uv = ( vec2( fullPix ) + 0.5 ) / vec2( textureSize( u_depthTexture, 0 ) );
	vec3 P_v = viewPosFromUvDepth( u_projectionMatrix, uv, zs );
	float gapHere = length( P_v - u_lightPosView ) - v_dist;
	if ( gapHere < u_selfBiasPx * pixW )
		discard;
	// MIN blending: R = nearest silhouette edge to the light, G = minus the farthest, BA = this pixel (the same for all fragments)
	FragColor = vec4( v_dist, -v_dist, vec2( pix ) );
}
