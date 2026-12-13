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
#extension GL_ARB_texture_gather: enable
#extension GL_ARB_texture_query_lod: enable

#define STGATILOV_USEGATHER 1

out vec4 FragColor;
uniform int u_shadowCapture;	// r_shadowCapture: output the shadow term of this light only (R = lit, G = drawn)

#pragma tdm_include "stages/interaction/interaction.common.fs.glsl"
#define TDM_allow_ARB_texture_gather STGATILOV_USEGATHER
#pragma tdm_include "tdm_shadowmaps.glsl"
#pragma tdm_include "tdm_shadowstencilsoft_ssabss.glsl"

uniform vec4 u_shadowRect;
uniform sampler2D u_shadowMap;
uniform vec2 u_renderResolution;
uniform int u_shadowMapDebug;
uniform int u_screenSoft;	// 1 = the soft shadow was computed in screen space (r_shadowMapScreenSoft), read it from u_screenSoftTexture
uniform sampler2D u_screenSoftTexture;

in vec3 var_LightDirWorld;

void main() {
	InteractionGeometry props;
	vec3 worldParallax;
	FragColor.rgb = computeInteraction(props, worldParallax);

	vec3 worldNormal = mat3(u_modelMatrix) * var_TangentBitangentNormalMatrix[2];
	if (props.localN.z < 0.0)	// #5862: reverse-sided material with Z < 0 normalmap
		worldNormal = -worldNormal;

	float captureShadow = 1.0;
	float captureGap = 0.0;
	if (checkFlag(u_flags, SFL_INTERACTION_SHADOWS)) {
		vec3 dirToLight = -var_LightDirWorld;
		if (checkFlag(u_flags, SFL_INTERACTION_PARALLAX_OFFSET_EXTERNAL_SHADOWS))
			dirToLight += worldParallax;
		bool cullFrontMode = checkFlag(u_flags, SFL_INTERACTION_SHADOW_MAP_CULL_FRONT);
		g_shadowMapCullFrontMargin = checkFlag(u_flags, SFL_INTERACTION_ENTITY_RECEIVER) ? SHADOWMAP_CULLFRONT_MARGIN_ENTITY : SHADOWMAP_CULLFRONT_MARGIN_WORLD;
		float shadowsCoeff;
		if (u_screenSoft != 0 && !checkFlag(u_flags, SFL_INTERACTION_PARALLAX_OFFSET_EXTERNAL_SHADOWS)) {
			vec2 screenSoft = texelFetch(u_screenSoftTexture, ivec2(gl_FragCoord.xy), 0).rg;
			shadowsCoeff = screenSoft.r;
			captureGap = screenSoft.g;
		} else {
			shadowsCoeff = computeShadowMapCoefficient(
				dirToLight, worldNormal,
				u_shadowMap, u_shadowRect,
				u_softShadowsQuality, u_softShadowsRadius,
				cullFrontMode
			);
		}
		captureShadow = shadowsCoeff;
		if (u_shadowMapDebug == 0) {
			FragColor.rgb *= shadowsCoeff;
		} else {
			// debug views (r_shadowMapDebug): the color of each light is added, so look at one light at a time
			bool cullFront = checkFlag(u_flags, SFL_INTERACTION_SHADOW_MAP_CULL_FRONT);
			vec3 dbg = vec3(shadowsCoeff);
			if (u_shadowMapDebug == 2) {
				// center sample decision: black = shadowed, white = lit, magenta = lit because shadow map texel is empty,
				// red = lit but within the error margin band (depth compare is ambiguous)
				float state = debugShadowMapCenter(dirToLight, worldNormal, u_shadowMap, u_shadowRect, cullFront).x;
				dbg = state < 0.5 ? vec3(0.0) : (state < 1.5 ? vec3(1.0) : (state < 2.5 ? vec3(1.0, 0.0, 1.0) : vec3(1.0, 0.0, 0.0)));
			} else if (u_shadowMapDebug == 6) {
				// penumbra layers: red = wide pass lit, green = near pass lit (1 where the near pass is not used), blue = separation of the layers
				dbg = g_penumbraDebug;
			} else if (u_shadowMapDebug == 5) {
				// absolute error margin of depth compare in shadow map texels (white = 50 texels)
				dbg = vec3(debugShadowMapCenter(dirToLight, worldNormal, u_shadowMap, u_shadowRect, cullFront).y / 50.0);
			}
			FragColor.rgb = dbg;
		}
	}
	FragColor.a = 1.0;
	if (u_shadowCapture != 0)
		FragColor = vec4(captureShadow, 1.0, captureGap, 1.0);
}
