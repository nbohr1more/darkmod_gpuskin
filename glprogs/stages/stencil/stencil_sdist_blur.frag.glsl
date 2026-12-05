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

// Smoothing of the silhouette distances, step 2: separable Gaussian blur of the premultiplied data (xyz = distance * mask, distance * mask, mask),
// 9 taps spaced u_step pixels apart, only taps on the same surface (depth within a tolerance) count. The weighted mean = xy / z.

uniform sampler2D u_src;
uniform sampler2D u_depthTexture;
uniform mat4 u_projectionMatrix;
uniform int u_dirX;
uniform int u_dirY;
uniform float u_step;
uniform float u_sigma;
uniform int u_div;

out vec4 FragColor;

float surfaceDepth( ivec2 bufPix ) {
	ivec2 sz = textureSize( u_depthTexture, 0 );
	ivec2 fp = clamp( bufPix * u_div + ivec2( u_div / 2 ), ivec2( 0 ), sz - ivec2( 1 ) );
	return abs( depthToZ( u_projectionMatrix, texelFetch( u_depthTexture, fp, 0 ).r ) );
}

void main() {
	ivec2 p = ivec2( gl_FragCoord.xy );
	ivec2 sz = textureSize( u_src, 0 );
	float zc = surfaceDepth( p );
	vec3 sum = vec3( 0.0 );
	for ( int i = -4; i <= 4; ++i ) {
		int off = int( floor( float( i ) * u_step + 0.5 ) );
		ivec2 q = clamp( p + ivec2( u_dirX, u_dirY ) * off, ivec2( 0 ), sz - ivec2( 1 ) );
		float fo = float( off );
		float w = exp( -0.5 * fo * fo / ( u_sigma * u_sigma ) );
		if ( abs( surfaceDepth( q ) - zc ) > 0.02 * zc + 0.5 )
			continue;	// another surface
		sum += w * texelFetch( u_src, q, 0 ).xyz;
	}
	FragColor = vec4( sum, 0.0 );
}
