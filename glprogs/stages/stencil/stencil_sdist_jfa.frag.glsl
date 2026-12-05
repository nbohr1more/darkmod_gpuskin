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

// Jump flooding: every pixel takes the data of the nearest (in screen space) pixel having a silhouette distance.
// The first pass converts G (stored as minus the distance, because of MIN blending) back.

uniform sampler2D u_src;
uniform int u_step;
uniform int u_first;

out vec4 FragColor;

void main() {
	ivec2 p = ivec2( gl_FragCoord.xy );
	ivec2 sz = textureSize( u_src, 0 );
	vec4 best = vec4( 6e4, 6e4, 0.0, 0.0 );
	float bestD2 = 1e30;
	for ( int j = -1; j <= 1; ++j ) {
		for ( int i = -1; i <= 1; ++i ) {
			ivec2 q = p + ivec2( i, j ) * u_step;
			if ( q.x < 0 || q.y < 0 || q.x >= sz.x || q.y >= sz.y )
				continue;
			vec4 v = texelFetch( u_src, q, 0 );
			if ( v.r >= 5e4 )
				continue;
			if ( u_first != 0 )
				v.g = -v.g;
			vec2 d = v.ba - vec2( p );
			float d2 = dot( d, d );
			if ( d2 < bestD2 ) {
				bestD2 = d2;
				best = v;
			}
		}
	}
	FragColor = best;
}
