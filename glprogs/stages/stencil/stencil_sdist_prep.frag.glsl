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

// Smoothing of the silhouette distances, step 1: the pixels written by the shadow volumes become (distance * 1, distance * 1, 1): data multiplied by a
// mask, so that the blur which follows gives the mean over the boundary pixels nearby (like the mean blocker depth of the blocker search of shadow maps).

uniform sampler2D u_src;

out vec4 FragColor;

void main() {
	vec4 v = texelFetch( u_src, ivec2( gl_FragCoord.xy ), 0 );
	if ( v.r >= 5e4 ) {
		FragColor = vec4( 0.0 );
		return;
	}
	// R = nearest silhouette edge to the light (= the largest gap to the receiver), G = minus the farthest one (= the smallest gap)
	FragColor = vec4( v.r, -v.g, 1.0, 0.0 );
}
