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

layout(points) in;
layout(triangle_strip, max_vertices = 24) out;

flat in int v_edgeID[];

flat out vec3 g_v0;
flat out vec3 g_v1;
flat out vec3 g_nSide;
flat out float g_R;	// light radius used for this edge (not smaller than MIN_ANGLE * distance to the light)
float g_edgeR = 0.01;

uniform mat4 u_projectionMatrix;
uniform mat4 u_modelViewMatrix;
uniform vec4 u_localLightOrigin;
uniform vec3 u_lightPosView;
uniform float u_softRadius;
#define MIN_WEDGE_TAN 0.002	// skip sub-pixel wedges below this half-angle tangent
#define MIN_ANGLE 0.01	// smallest apparent radius of the light seen from the edge (tangent)

uniform samplerBuffer u_verts;
uniform isamplerBuffer u_silEdges;
uniform isamplerBuffer u_indexes;
uniform int u_vertBase;
uniform int u_numEdges;
uniform int u_numTris;

struct WedgeVert {
	vec4 view;
	vec4 clip;
};

vec3 getPos(int v) {
	int b = u_vertBase + v * 15;
	return vec3(texelFetch(u_verts, b).x, texelFetch(u_verts, b + 1).x, texelFetch(u_verts, b + 2).x);
}

bool isFacing(int tri) {
	if (tri >= u_numTris)
		return true;
	vec3 p0 = getPos(texelFetch(u_indexes, tri * 3 + 0).x);
	vec3 p1 = getPos(texelFetch(u_indexes, tri * 3 + 1).x);
	vec3 p2 = getPos(texelFetch(u_indexes, tri * 3 + 2).x);
	vec3 n = cross(p0 - p1, p2 - p1);
	return dot(n, u_localLightOrigin.xyz - p1) >= 0.0;
}

vec3 clampForwardHemisphere(vec3 ax, vec3 offset, vec3 avgAxis) {
	vec3 F = ax + offset;
	float d = dot(F, avgAxis);
	if (d < 0.1) {
		float da = dot(ax, avgAxis);
		float doff = dot(offset, avgAxis);
		if (doff < -1e-6 && da > 0.1) {
			float t = clamp((0.1 - da) / doff, 0.0, 1.0);
			F = ax + t * offset;
		} else {
			F += avgAxis * (0.1 - d);
		}
	}
	return F;
}

WedgeVert makeWedgeVert(vec4 posView, inout int outAll) {
	WedgeVert wv;
	wv.view = posView;
	vec4 c = u_projectionMatrix * posView;
	wv.clip = c;
	int mask = 0;
	if (c.x + c.w < 0.0) mask |= 1;
	if (-c.x + c.w < 0.0) mask |= 2;
	if (c.y + c.w < 0.0) mask |= 4;
	if (-c.y + c.w < 0.0) mask |= 8;
	outAll &= mask;
	return wv;
}

void emitVertClip(vec4 clipPos, vec3 v0, vec3 v1, vec3 nSide) {
	g_v0 = v0;
	g_v1 = v1;
	g_nSide = nSide;
	g_R = g_edgeR;
	gl_Position = clipPos;
	EmitVertex();
}

void emitOutwardTri(WedgeVert A, WedgeVert B, WedgeVert C, vec3 outDir, vec3 v0, vec3 v1, vec3 nSide) {
	vec3 N;
	if (A.view.w > 0.5 && B.view.w > 0.5 && C.view.w < 0.5) {
		N = cross(B.view.xyz - A.view.xyz, C.view.xyz);
	} else if (A.view.w > 0.5 && B.view.w < 0.5 && C.view.w < 0.5) {
		N = cross(B.view.xyz, C.view.xyz);
	} else if (A.view.w < 0.5 && B.view.w < 0.5 && C.view.w < 0.5) {
		N = cross(B.view.xyz - A.view.xyz, C.view.xyz - A.view.xyz);
	} else {
		N = cross(C.view.xyz - B.view.xyz, A.view.xyz);
	}
	if (dot(N, outDir) < 0.0) {
		WedgeVert tmp = B;
		B = C;
		C = tmp;
	}
	emitVertClip(A.clip, v0, v1, nSide);
	emitVertClip(B.clip, v0, v1, nSide);
	emitVertClip(C.clip, v0, v1, nSide);
	EndPrimitive();
}

void main() {
	int e = v_edgeID[0];
	if (e < 0 || e >= u_numEdges)
		return;

	ivec4 se = texelFetch(u_silEdges, e);
	if (se.x >= u_numTris && se.y >= u_numTris)
		return;

	bool f1 = isFacing(se.x);
	bool f2 = isFacing(se.y);
	if (f1 == f2)
		return;

	vec3 pA = getPos(se.z);
	vec3 pB = getPos(se.w);
	if (dot(pB - pA, pB - pA) < 1e-10)
		return;

	bool mirrorSpace = determinant(mat3(u_modelViewMatrix)) < 0.0;
	bool swapEdge = (f1 != mirrorSpace);
	vec3 p0 = swapEdge ? pB : pA;
	vec3 p1 = swapEdge ? pA : pB;

	vec3 v0 = (u_modelViewMatrix * vec4(p0, 1.0)).xyz;
	vec3 v1 = (u_modelViewMatrix * vec4(p1, 1.0)).xyz;

	vec3 eDir = v1 - v0;
	float eLenSq = dot(eDir, eDir);
	if (eLenSq < 1e-10)
		return;
	vec3 eUnit = eDir * inversesqrt(eLenSq);
	vec3 mid = 0.5 * (v0 + v1);
	vec3 nSide = cross(eDir, mid - u_lightPosView);
	float nLen = length(nSide);
	if (nLen < 1e-8)
		return;
	nSide /= nLen;

	vec3 d0 = v0 - u_lightPosView;
	vec3 d1 = v1 - u_lightPosView;
	float len0Sq = dot(d0, d0);
	float len1Sq = dot(d1, d1);

	float R = max(max(u_softRadius, 0.01), MIN_ANGLE * 0.5 * (sqrt(len0Sq) + sqrt(len1Sq)));
	g_edgeR = R;
	float safety = 1.08;
	float tan0 = safety * clamp(R * inversesqrt(max(len0Sq - R * R, 0.01 * R * R)), 0.0, 6.0);
	float tan1 = safety * clamp(R * inversesqrt(max(len1Sq - R * R, 0.01 * R * R)), 0.0, 6.0);
	if (max(tan0, tan1) < MIN_WEDGE_TAN)
		return;

	vec3 ax0 = d0 * inversesqrt(max(len0Sq, 1e-6));
	vec3 ax1 = d1 * inversesqrt(max(len1Sq, 1e-6));

	vec3 side0 = nSide - dot(nSide, ax0) * ax0;
	float s0Len = length(side0);
	side0 = s0Len > 1e-5 ? side0 / s0Len : nSide;
	vec3 along0 = cross(side0, ax0);
	float a0Len = length(along0);
	if (a0Len > 1e-5) {
		along0 /= a0Len;
	} else {
		vec3 alt = eUnit - dot(eUnit, ax0) * ax0;
		along0 = length(alt) > 1e-5 ? normalize(alt) : eUnit;
	}
	if (dot(along0, eUnit) < 0.0)
		along0 = -along0;

	vec3 side1 = nSide - dot(nSide, ax1) * ax1;
	float s1Len = length(side1);
	side1 = s1Len > 1e-5 ? side1 / s1Len : nSide;
	vec3 along1 = cross(side1, ax1);
	float a1Len = length(along1);
	if (a1Len > 1e-5) {
		along1 /= a1Len;
	} else {
		vec3 alt = eUnit - dot(eUnit, ax1) * ax1;
		along1 = length(alt) > 1e-5 ? normalize(alt) : eUnit;
	}
	if (dot(along1, eUnit) < 0.0)
		along1 = -along1;

	vec3 avgRaw = ax0 + ax1;
	float avgLen = length(avgRaw);
	vec3 avgAxis = avgLen > 1e-4 ? (avgRaw / avgLen) : normalize(mid - u_lightPosView);

	int outAll = 15;
	WedgeVert P0     = makeWedgeVert(vec4(v0, 1.0), outAll);
	WedgeVert P1     = makeWedgeVert(vec4(v1, 1.0), outAll);
	WedgeVert F0_out = makeWedgeVert(vec4(clampForwardHemisphere(ax0, -tan0 * side0 - tan0 * along0, avgAxis), 0.0), outAll);
	WedgeVert F0_in  = makeWedgeVert(vec4(clampForwardHemisphere(ax0,  tan0 * side0 - tan0 * along0, avgAxis), 0.0), outAll);
	WedgeVert F1_out = makeWedgeVert(vec4(clampForwardHemisphere(ax1, -tan1 * side1 + tan1 * along1, avgAxis), 0.0), outAll);
	WedgeVert F1_in  = makeWedgeVert(vec4(clampForwardHemisphere(ax1,  tan1 * side1 + tan1 * along1, avgAxis), 0.0), outAll);
	if (outAll != 0)
		return;

	vec3 outSum = side0 + side1;
	vec3 outOuter = length(outSum) > 1e-4 ? -normalize(outSum) : -nSide;
	vec3 outInner = -outOuter;

	if (tan0 >= tan1) {
		emitOutwardTri(P0, P1, F0_out, outOuter, v0, v1, nSide);
		emitOutwardTri(P1, F1_out, F0_out, outOuter, v0, v1, nSide);
		emitOutwardTri(P1, P0, F0_in, outInner, v0, v1, nSide);
		emitOutwardTri(P1, F0_in, F1_in, outInner, v0, v1, nSide);
	} else {
		emitOutwardTri(P0, P1, F1_out, outOuter, v0, v1, nSide);
		emitOutwardTri(P0, F1_out, F0_out, outOuter, v0, v1, nSide);
		emitOutwardTri(P1, P0, F1_in, outInner, v0, v1, nSide);
		emitOutwardTri(P0, F0_in, F1_in, outInner, v0, v1, nSide);
	}
	emitOutwardTri(P0, F0_out, F0_in, -along0, v0, v1, nSide);
	emitOutwardTri(P1, F1_in, F1_out, along1, v0, v1, nSide);
	emitOutwardTri(F0_out, F1_out, F1_in, avgAxis, v0, v1, nSide);
	emitOutwardTri(F0_out, F1_in, F0_in, avgAxis, v0, v1, nSide);
}