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

#include "precompiled.h"
#include <vector>
#include <algorithm>

#include "renderer/backend/stages/InteractionStage.h"

#include "renderer/backend/RenderBackend.h"
#include "renderer/backend/GLSLProgramManager.h"
#include "renderer/backend/GLSLUniforms.h"
#include "renderer/backend/FrameBuffer.h"
#include "renderer/backend/FrameBufferManager.h"
#include "renderer/backend/stages/AmbientOcclusionStage.h"
#include "renderer/resources/Image.h"

#include "glprogs/tdm_constants_shared.glsl"

idCVar r_shadowMapOnTranslucent(
	"r_shadowMapOnTranslucent", "1", CVAR_BOOL | CVAR_RENDERER | CVAR_ARCHIVE,
	"Are shadows cast on translucent surfaces?\n"
	"Note: stencil shadows cannot work on translucent objects."
);

idCVar r_stencilSoftContact(
	"r_stencilSoftContact", "1", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"Soft stencil shadows: strength (0..1) of the screen-space contact ray march which darkens depth-based light leaks in creases of world surfaces. 0 = off.\n"
	"Tuned by r_shadowMapContactDist/Steps/Thickness/Blur/BlurDark/CreaseRadius and the leak distance fade cvars. Crease mode follows r_shadowMapContactCreaseMode (0 = everywhere, otherwise only in creases).",
	0.0f, 1.0f
);

idCVar r_stencilSoftContactCone(
	"r_stencilSoftContactCone", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"Soft stencil shadows: growth of the contact march cone per world unit along the ray (the shadow map version is r_shadowMapContactCone). The stencil shadow already has its own penumbra, so 0 (hard ray) avoids a second halo.",
	0.0f, 1.0f
);

idCVar r_stencilSoftContactBlur(
	"r_stencilSoftContactBlur", "0", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"Soft stencil shadows: base radius (world units) of the contact march cone (the shadow map version is r_shadowMapContactBlur).",
	0.0f, 16.0f
);

idCVar r_stencilSoftContactGate(
	"r_stencilSoftContactGate", "3", CVAR_RENDERER | CVAR_ARCHIVE | CVAR_FLOAT,
	"Soft stencil shadows: the contact march runs on lit pixels only within this distance (pixels) of a stencil shadow, the second search ring is 2.5 times farther. Smaller = the march fixes only the leaks right next to a shadow and adds no halo around it.",
	1.0f, 16.0f
);

idCVar r_stencilSoftContactDebug(
	"r_stencilSoftContactDebug", "0", CVAR_RENDERER | CVAR_INTEGER,
	"r_stencilSoftContact debug view of world surfaces (add one light at a time): 1 = crease weight, 2 = weight after the near-shadow gate, 3 = occlusion, 4 = final shadow term. 0 = off."
);

struct InteractionStage::Uniforms : GLSLUniformGroup {
	UNIFORM_GROUP_DEF( Uniforms )

	DEFINE_UNIFORM( int, flags )

	DEFINE_UNIFORM( sampler, normalTexture )
	DEFINE_UNIFORM( sampler, diffuseTexture )
	DEFINE_UNIFORM( sampler, specularTexture )
	DEFINE_UNIFORM( sampler, parallaxTexture )
	DEFINE_UNIFORM( sampler, lightProjectionTexture )
	DEFINE_UNIFORM( sampler, lightProjectionCubemap )
	DEFINE_UNIFORM( sampler, lightFalloffTexture )
	DEFINE_UNIFORM( sampler, lightDiffuseCubemap )
	DEFINE_UNIFORM( sampler, lightSpecularCubemap )
	DEFINE_UNIFORM( sampler, ssaoTexture )
	DEFINE_UNIFORM( vec3, globalViewOrigin )
	DEFINE_UNIFORM( vec3, globalLightOrigin )

	DEFINE_UNIFORM( float, gamma )
	DEFINE_UNIFORM( float, minLevel )
	DEFINE_UNIFORM( vec2, renderResolution )

	DEFINE_UNIFORM( int, softShadowsQuality )
	DEFINE_UNIFORM( sampler, penumbraTexture )
	DEFINE_UNIFORM( sampler, screenSoftTexture )
	DEFINE_UNIFORM( int, screenSoft )
	DEFINE_UNIFORM( int, penumbraMode )
	DEFINE_UNIFORM( int, ssabssPregap )
	DEFINE_UNIFORM( float, ssabssMerge )
	DEFINE_UNIFORM( float, wedgeMinBlurPx )
	DEFINE_UNIFORM( float, wedgeLodDist )
	DEFINE_UNIFORM( int, wedgeFallback )
	DEFINE_UNIFORM( int, alphaSoftShadowsQuality )
	DEFINE_UNIFORM( float, softShadowsRadius )
	DEFINE_UNIFORM( int, shadowMapDebug )
	DEFINE_UNIFORM( vec3, shadowMapContact )
	DEFINE_UNIFORM( float, softShadowsFilter )
	DEFINE_UNIFORM( float, shadowMapContactThickness )
	DEFINE_UNIFORM( vec2, shadowMapContactBlur )
	DEFINE_UNIFORM( vec2, shadowMapContactCone )
	DEFINE_UNIFORM( int, stencilContactDebug )
	DEFINE_UNIFORM( float, stencilContactGate )
	DEFINE_UNIFORM( float, stencilSoftMaxBlur )
	DEFINE_UNIFORM( float, lightRadiusScale )
	DEFINE_UNIFORM( float, shadowMapMinAngle )
	DEFINE_UNIFORM( float, shadowMapMinBlurTexels )
	DEFINE_UNIFORM( float, ssabssMinAngle )
	DEFINE_UNIFORM( float, ssabssMinBlurPx )
	DEFINE_UNIFORM( float, ssabssBlurQuad )
	DEFINE_UNIFORM( float, ssabssOverlapDarken )
	DEFINE_UNIFORM( float, ssabssBlockerSteps )
	DEFINE_UNIFORM( float, ssabssBlockerCone )
	DEFINE_UNIFORM( float, ssabssBlockerBias )
	DEFINE_UNIFORM( float, ssabssBlockerRelax )
	DEFINE_UNIFORM( float, ssabssFallback )
	DEFINE_UNIFORM( float, ssabssFarBlend )
	DEFINE_UNIFORM( float, penumbraCapScale )
	DEFINE_UNIFORM( float, ssabssWidthScale )
	DEFINE_UNIFORM( float, viewHalfDist )
	DEFINE_UNIFORM( int, shadowCapture )
	DEFINE_UNIFORM( float, wedgeFallbackInner )
	DEFINE_UNIFORM( int, wedgeDebug )
	DEFINE_UNIFORM( vec2, shadowMapContactCrease )
	DEFINE_UNIFORM( vec2, shadowMapSsaoFade )
	DEFINE_UNIFORM( vec4, shadowRect )
	DEFINE_UNIFORM( sampler, stencilTexture )
	DEFINE_UNIFORM( sampler, depthTexture )
	DEFINE_UNIFORM( sampler, shadowMap )
	DEFINE_UNIFORM( ivec2, stencilMipmapsLevel )
	DEFINE_UNIFORM( vec4, stencilMipmapsScissor )
	DEFINE_UNIFORM( sampler, stencilMipmapsTexture )

	DEFINE_UNIFORM( mat4, modelMatrix )
	DEFINE_UNIFORM( mat4, modelViewMatrix )
	DEFINE_UNIFORM( mat4, projectionMatrix )
	DEFINE_UNIFORM( vec4, bumpMatrix/*[2]*/ )
	DEFINE_UNIFORM( vec4, parallaxMatrix/*[2]*/ )
	DEFINE_UNIFORM( vec4, diffuseMatrix/*[2]*/ )
	DEFINE_UNIFORM( vec4, specularMatrix/*[2]*/ )
	DEFINE_UNIFORM( mat4, lightProjectionFalloff )
	DEFINE_UNIFORM( vec4, lightTextureMatrix/*[2]*/ )
	DEFINE_UNIFORM( vec4, colorModulate )
	DEFINE_UNIFORM( vec4, colorAdd )
	DEFINE_UNIFORM( vec4, diffuseColor )
	DEFINE_UNIFORM( vec4, specularColor )

	DEFINE_UNIFORM( vec2, parallaxHeightScale )
	DEFINE_UNIFORM( ivec3, parallaxIterations )
	DEFINE_UNIFORM( float, parallaxGrazingAngle )
	DEFINE_UNIFORM( float, parallaxShadowSoftness )
};

enum TextureUnits {
	TU_NORMAL = 0,
	TU_DIFFUSE = 1,
	TU_SPECULAR = 2,
	TU_LIGHT_PROJECT = 3,
	TU_LIGHT_PROJECT_CUBE = 4,
	TU_LIGHT_FALLOFF = 5,
	TU_LIGHT_DIFFUSE_CUBE = 6,
	TU_LIGHT_SPECULAR_CUBE = 7,
	TU_SSAO = 8,
	TU_SHADOW_MAP = 9,
	TU_SHADOW_DEPTH = 10,
	TU_SHADOW_STENCIL = 11,
	TU_SHADOW_STENCIL_MIPMAPS = 12,
	TU_PARALLAX = 13,
	TU_SHADOW_PENUMBRA = 14,
};

void InteractionStage::LoadInteractionShader( GLSLProgram *shader, const idStr &baseName ) {
	shader->LoadFromFiles( "stages/interaction/" + baseName + ".vs.glsl", "stages/interaction/" + baseName + ".fs.glsl" );
	Uniforms *uniforms = shader->GetUniformGroup<Uniforms>();
	uniforms->lightProjectionCubemap.Set( TU_LIGHT_PROJECT_CUBE );
	uniforms->lightProjectionTexture.Set( TU_LIGHT_PROJECT );
	uniforms->lightFalloffTexture.Set( TU_LIGHT_FALLOFF );
	uniforms->lightDiffuseCubemap.Set( TU_LIGHT_DIFFUSE_CUBE );
	uniforms->lightSpecularCubemap.Set( TU_LIGHT_SPECULAR_CUBE );
	uniforms->ssaoTexture.Set( TU_SSAO );
	uniforms->stencilTexture.Set( TU_SHADOW_STENCIL );
	uniforms->stencilMipmapsTexture.Set( TU_SHADOW_STENCIL_MIPMAPS );
	uniforms->penumbraTexture.Set( TU_SHADOW_PENUMBRA );
	uniforms->screenSoftTexture.Set( TU_SHADOW_PENUMBRA );
	uniforms->depthTexture.Set( TU_SHADOW_DEPTH );
	uniforms->shadowMap.Set( TU_SHADOW_MAP );
	uniforms->normalTexture.Set( TU_NORMAL );
	uniforms->diffuseTexture.Set( TU_DIFFUSE );
	uniforms->specularTexture.Set( TU_SPECULAR );
	uniforms->parallaxTexture.Set( TU_PARALLAX );
}


InteractionStage::InteractionStage() {}

void InteractionStage::Init() {
	ambientInteractionShader = programManager->LoadFromGenerator( "interaction_ambient", 
		[this](GLSLProgram *shader) { LoadInteractionShader( shader, "interaction.ambient" ); } );
	stencilInteractionShader = programManager->LoadFromGenerator( "interaction_stencil", 
		[this](GLSLProgram *shader) { LoadInteractionShader( shader, "interaction.stencil" ); } );
	shadowMapInteractionShader = programManager->LoadFromGenerator( "interaction_shadowmap", 
		[this](GLSLProgram *shader) { LoadInteractionShader( shader, "interaction.shadowmap" ); } );
}

void InteractionStage::Shutdown() {
	ShutdownScreenSoft();
}

bool InteractionStage::ShouldDrawLight( const viewLight_t *vLight ) const {
	if ( vLight->lightShader->IsFogLight() || vLight->lightShader->IsBlendLight() )
		return false;

	// if there are no interactions, get out!
	if ( !vLight->localInteractions && !vLight->globalInteractions && !vLight->translucentInteractions )
		return false;

	return true;
}

void InteractionStage::DrawInteractions( const viewDef_t *viewDef, const viewLight_t *vLight, DrawSurfaceList list, const TiledCustomMipmapStage *stencilShadowMipmaps ) {
	drawSurf_t *interactionSurfs = nullptr;
	if ( list == DSL_GLOBAL ) {
		interactionSurfs = vLight->globalInteractions;
	} else if ( list == DSL_LOCAL ) {
		interactionSurfs = vLight->localInteractions;
	} else if ( list == DSL_TRANSLUCENT ) {
		interactionSurfs = vLight->translucentInteractions;
	}

	if ( !interactionSurfs ) {
		return;
	}
	if ( r_skipTranslucent.GetBool() && list == DSL_TRANSLUCENT ) {
		return;
	}

	if ( vLight->lightShader->IsAmbientLight() ) {
		if ( r_skipAmbient.GetInteger() & 2 )
			return;
	} else if ( r_skipInteractions.GetBool() ) {
		if( r_skipInteractions.GetInteger() == 1 || !vLight->lightDef->parms.noShadows )
			return;
	}

	TRACE_GL_SCOPE( "DrawInteractions" );

	this->viewDef = viewDef;
	this->vLight = vLight;
	int lightFlags = 0;

	// shadow maps with the softening done in screen space: world receivers read the filtered result (entities keep the light-space filter)
	screenSoftReady = false;
	if ( list == DSL_GLOBAL )
		screenSoftReady = FillScreenSoftShadow( viewDef, vLight );

	// if using float buffers, alpha values are not clamped and can stack up quite high, since most interactions add 1 to its value
	// this in turn causes issues with some shader stage materials that use DST_ALPHA blending.
	// masking the alpha channel for interactions seems to fix those issues, but only do it for float buffers in case it has
	// unwanted side effects
	int alphaMask = r_fboColorBits.GetInteger() == 64 ? GLS_ALPHAMASK : 0;

	int depthFunc = list == DSL_TRANSLUCENT ? GLS_DEPTHFUNC_LESS : GLS_DEPTHFUNC_EQUAL;

	// perform setup here that will be constant for all interactions
	GL_State( GLS_SRCBLEND_ONE | GLS_DSTBLEND_ONE | GLS_DEPTHMASK | alphaMask | depthFunc );

	backEnd.currentScissor = vLight->scissorRect;
	FB_ApplyScissor();

	// bind the vertex and fragment program
	ChooseInteractionProgram( vLight, list == DSL_TRANSLUCENT, lightFlags );
	// surfaces with noSelfShadow live in the local list: they must not be darkened by
	// the screen-space contact march, since it would see their own geometry as blockers
	{
		extern idCVarBool r_shadowMapContactSkipNoSelfShadow;
		if ( list == DSL_LOCAL && r_shadowMapContactSkipNoSelfShadow )
			lightFlags &= ~SFL_INTERACTION_SHADOW_MAP_CONTACT;
	}
	if ( list != DSL_GLOBAL )
		lightFlags |= SFL_INTERACTION_ENTITY_RECEIVER;
	if ( vLight->lightShader->IsCubicLight() )
		lightFlags |= SFL_LIGHT_CUBIC;
	uniforms->globalLightOrigin.Set( vLight->globalLightOrigin );
	uniforms->globalViewOrigin.Set( viewDef->renderView.vieworg );
	uniforms->renderResolution.Set( frameBuffers->activeFbo->Width(), frameBuffers->activeFbo->Height() );
	uniforms->projectionMatrix.Set( viewDef->projectionMatrix );

	idList<const drawSurf_t *> drawSurfs;
	for ( const drawSurf_t *surf = interactionSurfs; surf; surf = surf->nextOnLight) {
		drawSurfs.AddGrow( surf );
	}
	std::sort( drawSurfs.begin(), drawSurfs.end(), [](const drawSurf_t *a, const drawSurf_t *b) {
		if ( a->ambientCache.isStatic != b->ambientCache.isStatic )
			return a->ambientCache.isStatic;
		if ( a->indexCache.isStatic != b->indexCache.isStatic )
			return a->indexCache.isStatic;

		return a->material < b->material;
	} );

	if ( vLight->lightShader->IsAmbientLight() ) {
		// stgatilov #6090: ambient lights can have cubemaps indexed by surface normal
		// separately for diffuse and specular

		idImage *cubemap = vLight->lightShader->LightAmbientDiffuse();
		if ( cubemap ) {
			lightFlags |= SFL_LIGHT_AMBIENT_HAS_DIFFUSE_CUBEMAP;
			GL_SelectTexture( TU_LIGHT_DIFFUSE_CUBE );
			cubemap->Bind();
		}

		cubemap = vLight->lightShader->LightAmbientSpecular();
		if ( cubemap ) {
			lightFlags |= SFL_LIGHT_AMBIENT_HAS_SPECULAR_CUBEMAP;
			GL_SelectTexture( TU_LIGHT_SPECULAR_CUBE );
			cubemap->Bind();
		}
	}

	GL_SelectTexture( TU_LIGHT_FALLOFF );
	vLight->falloffImage->Bind();

	if ( r_softShadowsQuality.GetBool() && !viewDef->IsLightGem() || vLight->shadows == LS_MAPS )
		BindShadowTexture( stencilShadowMipmaps );

	if ( ( lightFlags & SFL_INTERACTION_ALPHA_SHADOW ) && vLight->shadowMapPage.width <= 0 ) {
		GL_SelectTexture( TU_SHADOW_MAP );
		globalImages->shadowAtlas->Bind();
	}

	if( vLight->lightShader->IsAmbientLight() && ambientOcclusion->ShouldEnableForCurrentView() ) {
		ambientOcclusion->BindSSAOTexture( TU_SSAO );
	}

	if ( stencilShadowMipmaps && stencilShadowMipmaps->IsFilled() ) {
		GL_SelectTexture( TU_SHADOW_STENCIL_MIPMAPS );
		stencilShadowMipmaps->BindMipmapTexture();
		// note: correct level is evaluated when mipmaps object is created
		int useLevel = stencilShadowMipmaps->GetMaxLevel();
		int baseLevel = stencilShadowMipmaps->GetBaseLevel();
		// exact filled rectangle in texels of the stencil image (inclusive): the shader derives tile bounds from it
		idScreenRect scissor = stencilShadowMipmaps->GetScissorAtLevel( 0 );
		uniforms->stencilMipmapsLevel.Set( useLevel, baseLevel );
		uniforms->stencilMipmapsScissor.Set( (float)scissor.x1, (float)scissor.y1, (float)scissor.x2, (float)scissor.y2 );
	}
	else {
		uniforms->stencilMipmapsLevel.Set( -1, -1 );
	}

	// penumbra pre-pass / wedge buffer of soft stencil shadows
	const int wedgeMode = R_SoftShadowsWedgeMode();
	bool useWedge = penumbraImage && wedgeMode > 0 && r_softShadowsQuality.GetBool() && !viewDef->IsLightGem() && vLight->shadowMapPage.width <= 0;
	bool usePenumbra = !useWedge && penumbraImage && r_softShadowsQuality.GetBool() && !viewDef->IsLightGem() && vLight->shadowMapPage.width <= 0;
	uniforms->penumbraMode.Set( useWedge ? ( wedgeMode >= 2 ? 3 : 2 ) : ( usePenumbra ? 1 : 0 ) );
	{
		extern idCVar r_softShadowsBlockerMerge;
		uniforms->ssabssMerge.Set( r_softShadowsBlockerMerge.GetFloat() );
	}
	uniforms->ssabssPregap.Set( usePenumbra ? 1 : 0 );	// only r_shadows 1: the blocker pre-pass; the wedge buffer of r_shadows 3 is left alone
	{
		extern idCVar r_softShadowsWedgeMinBlur, r_softShadowsWedgeLodDist, r_softShadowsWedgeFallback;
		uniforms->wedgeMinBlurPx.Set( idMath::Fmax( r_softShadowsWedgeMinBlur.GetFloat(), 0.0f ) );
		uniforms->wedgeLodDist.Set( idMath::Fmax( r_softShadowsWedgeLodDist.GetFloat(), 0.0f ) );
		uniforms->wedgeFallback.Set( r_softShadowsWedgeFallback.GetBool() ? 1 : 0 );
	}
	if ( useWedge || usePenumbra ) {
		GL_SelectTexture( TU_SHADOW_PENUMBRA );
		penumbraImage->Bind();
	}
	uniforms->screenSoft.Set( screenSoftReady && list == DSL_GLOBAL ? 1 : 0 );
	if ( screenSoftReady && list == DSL_GLOBAL ) {
		GL_SelectTexture( TU_SHADOW_PENUMBRA );
		softImage->Bind();
	}

	const idMaterial *lightShader = vLight->lightShader;
	for ( int lightStageNum = 0; lightStageNum < lightShader->GetNumStages(); lightStageNum++ ) {
		const shaderStage_t	*lightStage = lightShader->GetStage( lightStageNum );

		// ignore stages that fail the condition
		if ( !vLight->IsStageEnabled( lightStage ) ) {
			continue;
		}

		if ( vLight->lightShader->IsCubicLight() ) {
			GL_SelectTexture( TU_LIGHT_PROJECT_CUBE );
			lightStage->texture.image->Bind();
		}
		else {
			GL_SelectTexture( TU_LIGHT_PROJECT );
			lightStage->texture.image->Bind();
		}
		// careful - making bindless textures resident could bind an arbitrary texture to the currently active
		// slot, so reset this to something that is safe to override in bindless mode!
		GL_SelectTexture(TU_NORMAL);

		for ( const drawSurf_t *surf : drawSurfs ) {
			if ( !surf->ambientCache.IsValid() || !surf->indexCache.IsValid() ) {
#ifdef _DEBUG
				common->Printf( "InteractionStage: missing vertex or index cache\n" );
#endif
				continue;
			}

			ApplyDepthTweaks depthTweaks( surf );

			ProcessSingleSurface( vLight, lightStage, surf, lightFlags );
		}
	}

	GL_SelectTexture( 0 );

	GLSLProgram::Deactivate();
}

void InteractionStage::BindShadowTexture( const TiledCustomMipmapStage *stencilShadowMipmaps ) {
	if ( vLight->shadowMapPage.width > 0 ) {
		GL_SelectTexture( TU_SHADOW_MAP );
		globalImages->shadowAtlas->Bind();
		extern idCVar r_shadowMapContact;
		if ( r_shadowMapContact.GetFloat() > 0.0f && R_EarlyDepthAvailable( viewDef ) ) {
			// scene depth for the contact ray march: only worldspawn / brush geometry if r_shadowMapContactWorldOnly (see DepthStage)
			GL_SelectTexture( TU_SHADOW_DEPTH );
			if ( R_ContactUsesWorldDepth( viewDef ) ) {
				globalImages->worldDepthImage->Bind();
			} else {
				globalImages->currentDepthImage->Bind();
			}
		}
	} else {
		GL_SelectTexture( TU_SHADOW_DEPTH );
		globalImages->currentDepthImage->Bind();

		GL_SelectTexture( TU_SHADOW_STENCIL );
		globalImages->shadowDepthFbo->Bind();
		if (globalImages->shadowDepthFbo->texnum != idImage::TEXTURE_NOT_LOADED)
			qglTexParameteri( GL_TEXTURE_2D, GL_DEPTH_STENCIL_TEXTURE_MODE, GL_STENCIL_INDEX );
	}
}

void InteractionStage::ChooseInteractionProgram( const viewLight_t *vLight, bool translucent, int &lightFlags ) {
	if ( vLight->lightShader->IsAmbientLight() ) {
		interactionShader = ambientInteractionShader;
	} else if ( vLight->shadowMapPage.width > 0 ) {
		interactionShader = shadowMapInteractionShader;
	} else {
		interactionShader = stencilInteractionShader;
	}
	interactionShader->Activate();

	uniforms = interactionShader->GetUniformGroup<Uniforms>();
	uniforms->gamma.Set( viewDef->IsLightGem() ? 1 : r_ambientGamma.GetFloat() );
	uniforms->minLevel.Set( r_ambientMinLevel.GetFloat() );
	if ( ambientOcclusion->ShouldEnableForCurrentView() )
		lightFlags |= SFL_LIGHT_AMBIENT_HAS_SSAO;

	bool doShadows = !vLight->noShadows && vLight->lightShader->LightCastsShadows();
	// stgatilov #6490: stencil shadows cannot properly cast shadows on translucent objects
	// so we force-disable all shadows for stencil, and normally do the same for shadow maps too
	if ( translucent && !( r_shadowMapOnTranslucent.GetBool() && vLight->shadowMapPage.width > 0 ) )
		doShadows = false;

	if ( doShadows ) {
		lightFlags |= SFL_INTERACTION_SHADOWS;
		const renderCrop_t &page = vLight->shadowMapPage.width > 0 ? vLight->shadowMapPage : vLight->alphaShadowPage;
		// stencil light with alpha-tested casters: their shadow map is multiplied in
		if ( vLight->shadowMapPage.width <= 0 && vLight->alphaShadowPage.width > 0 && !vLight->lightShader->IsAmbientLight() ) {
			lightFlags |= SFL_INTERACTION_ALPHA_SHADOW;
		}
		// https://stackoverflow.com/questions/5879403/opengl-texture-coordinates-in-pixel-space
		idVec4 v( page.x, page.y, 0, page.width-1 );
		v.ToVec2() = (v.ToVec2() * 2 + idVec2( 1, 1 )) / (2 * 6 * r_shadowMapSize.GetInteger());
		v.w /= 6 * r_shadowMapSize.GetFloat();
		uniforms->shadowRect.Set( v );
	}
	extern idCVarBool r_shadowMapCullFront;
	if ( r_shadowMapCullFront.GetBool() ) {
		lightFlags |= SFL_INTERACTION_SHADOW_MAP_CULL_FRONT;
		extern idCVar r_shadowMapContact, r_shadowMapContactDist, r_shadowMapContactSteps;
		extern idCVar r_shadowMapContactCreaseMode, r_shadowMapContactCreaseRadius;
		if ( r_shadowMapContact.GetFloat() > 0.0f && doShadows && vLight->shadowMapPage.width > 0 && R_EarlyDepthAvailable( viewDef ) ) {
			lightFlags |= SFL_INTERACTION_SHADOW_MAP_CONTACT;
			extern idCVar r_shadowMapContactThickness, r_shadowMapContactBlur, r_shadowMapContactBlurDark, r_shadowMapContactCone, r_shadowMapContactLightRadius;
			uniforms->shadowMapContactBlur.Set( r_shadowMapContactBlur.GetFloat(), r_shadowMapContactBlurDark.GetFloat() );
			uniforms->shadowMapContactCone.Set( r_shadowMapContactCone.GetFloat(), r_shadowMapContactLightRadius.GetFloat() );
			uniforms->shadowMapContactThickness.Set( r_shadowMapContactThickness.GetFloat() );
			uniforms->shadowMapContactCrease.Set( (float)r_shadowMapContactCreaseMode.GetInteger(), r_shadowMapContactCreaseRadius.GetFloat() );
			uniforms->shadowMapContact.Set( r_shadowMapContact.GetFloat(), r_shadowMapContactDist.GetFloat(), (float)r_shadowMapContactSteps.GetInteger() );
			// the march is expensive and leaks are small far away: it is applied near the viewer and fades out smoothly with the distance
			extern idCVar r_shadowMapCullFrontSsaoLeakNear, r_shadowMapCullFrontSsaoLeakDist;
			float fadeEnd = r_shadowMapCullFrontSsaoLeakDist.GetFloat();
			float fadeStart = fadeEnd > 0.0f ? idMath::Fmin( r_shadowMapCullFrontSsaoLeakNear.GetFloat(), fadeEnd * 0.99f ) : 0.0f;
			uniforms->shadowMapSsaoFade.Set( fadeStart, fadeEnd );
		}
	}

	// stencil light: screen-space contact march for creases (the local list drops the flag later: world surfaces only)
	if ( r_stencilSoftContact.GetFloat() > 0.0f && doShadows && vLight->shadowMapPage.width <= 0 && !vLight->lightShader->IsAmbientLight()
		&& ( vLight->globalShadows || vLight->localShadows ) && r_softShadowsQuality.GetInteger() > 0 && !viewDef->IsLightGem() ) {
		lightFlags |= SFL_INTERACTION_SHADOW_MAP_CONTACT;
		extern idCVar r_shadowMapContactDist, r_shadowMapContactSteps, r_shadowMapContactThickness, r_shadowMapContactBlur, r_shadowMapContactBlurDark;
		extern idCVar r_shadowMapContactCone, r_shadowMapContactLightRadius;
		extern idCVar r_shadowMapContactCreaseMode, r_shadowMapContactCreaseRadius;
		extern idCVar r_shadowMapCullFrontSsaoLeakNear, r_shadowMapCullFrontSsaoLeakDist;
		uniforms->shadowMapContact.Set( r_stencilSoftContact.GetFloat(), r_shadowMapContactDist.GetFloat(), (float)r_shadowMapContactSteps.GetInteger() );
		uniforms->shadowMapContactThickness.Set( r_shadowMapContactThickness.GetFloat() );
		extern idCVar r_stencilSoftContactCone, r_stencilSoftContactBlur, r_stencilSoftContactGate;
		uniforms->shadowMapContactBlur.Set( r_stencilSoftContactBlur.GetFloat(), r_shadowMapContactBlurDark.GetFloat() );
		uniforms->shadowMapContactCone.Set( r_stencilSoftContactCone.GetFloat(), r_shadowMapContactLightRadius.GetFloat() );
		uniforms->stencilContactGate.Set( r_stencilSoftContactGate.GetFloat() );
		uniforms->stencilContactDebug.Set( r_stencilSoftContactDebug.GetInteger() );
		// (mode: 1 = only in creases measured from the depth buffer, 0 = everywhere; ring radius in world units)
		uniforms->shadowMapContactCrease.Set( r_shadowMapContactCreaseMode.GetInteger() == 0 ? 0.0f : 1.0f, r_shadowMapContactCreaseRadius.GetFloat() );
		float fadeEnd = r_shadowMapCullFrontSsaoLeakDist.GetFloat();
		float fadeStart = fadeEnd > 0.0f ? idMath::Fmin( r_shadowMapCullFrontSsaoLeakNear.GetFloat(), fadeEnd * 0.99f ) : 0.0f;
		uniforms->shadowMapSsaoFade.Set( fadeStart, fadeEnd );
	}

	if ( doShadows && ( vLight->globalShadows || vLight->localShadows ) && !viewDef->IsLightGem() ) {
		uniforms->softShadowsQuality.Set( r_softShadowsQuality.GetInteger() );
	} else {
		uniforms->softShadowsQuality.Set( 0 );
	}
	// the alpha shadow map does not depend on stencil texture: it is soft (with contact hardening) even if the light has no stencil shadows
	uniforms->alphaSoftShadowsQuality.Set( ( ( lightFlags & SFL_INTERACTION_ALPHA_SHADOW ) && !viewDef->IsLightGem() ) ? r_softShadowsQuality.GetInteger() : 0 );
	extern idCVar r_softShadowsFilter;
	uniforms->softShadowsFilter.Set( r_softShadowsFilter.GetInteger() );
	extern idCVar r_stencilSoftMaxBlur;
	uniforms->stencilSoftMaxBlur.Set( r_stencilSoftMaxBlur.GetFloat() );
	extern idCVar r_softShadowsWedgeRadiusScale, r_softShadowsScreenMinBlurPx, r_softShadowsScreenBlurQuad, r_softShadowsOverlapDarken, r_softShadowsScreenFallback, r_softShadowsScreenFarBlend, r_softShadowsBlockerSteps, r_softShadowsBlockerCone, r_softShadowsBlockerBias, r_softShadowsWedgeMinAngle, r_softShadowsWedgeFallbackInner, r_softShadowsWedgeDebug, r_softShadowsPenumbraCap, r_softShadowsViewHalfDist, r_stencilSoftWidthScale, r_shadowMapScreenSoftWidthScale;
	uniforms->lightRadiusScale.Set( r_softShadowsWedgeRadiusScale.GetFloat() );
	{
		extern idCVar r_softShadowsWedgeMinAngle, r_shadowMapMinBlurTexels;
		uniforms->shadowMapMinBlurTexels.Set( r_shadowMapMinBlurTexels.GetFloat() );
		uniforms->shadowMapMinAngle.Set( idMath::Fmax( r_softShadowsWedgeMinAngle.GetFloat(), 0.0f ) );
	}
	uniforms->ssabssMinAngle.Set( idMath::Fmax( r_softShadowsWedgeMinAngle.GetFloat(), 0.0f ) );
	uniforms->ssabssMinBlurPx.Set( idMath::Fmax( r_softShadowsScreenMinBlurPx.GetFloat(), 0.0f ) );
	uniforms->ssabssBlurQuad.Set( idMath::ClampFloat( 0.0f, 1.0f, r_softShadowsScreenBlurQuad.GetFloat() ) );
	uniforms->ssabssOverlapDarken.Set( idMath::Fmax( r_softShadowsOverlapDarken.GetFloat(), 0.0f ) );
	uniforms->ssabssBlockerSteps.Set( r_softShadowsBlockerSteps.GetFloat() );
	uniforms->ssabssBlockerCone.Set( r_softShadowsBlockerCone.GetFloat() );
	uniforms->ssabssBlockerBias.Set( r_softShadowsBlockerBias.GetFloat() );
	{
		extern idCVar r_softShadowsBlockerRelax;
		uniforms->ssabssBlockerRelax.Set( r_softShadowsBlockerRelax.GetFloat() );
	}
	uniforms->ssabssFallback.Set( idMath::Fmax( r_softShadowsScreenFallback.GetFloat(), 0.0f ) );
	uniforms->ssabssFarBlend.Set( idMath::ClampFloat( 0.0f, 1.0f, r_softShadowsScreenFarBlend.GetFloat() ) );
	uniforms->ssabssWidthScale.Set( idMath::Fmax( r_stencilSoftWidthScale.GetFloat(), 0.0f ) );
	uniforms->shadowCapture.Set( shadowCaptureMode ? 1 : 0 );
	uniforms->penumbraCapScale.Set( idMath::Fmax( r_softShadowsPenumbraCap.GetFloat(), 0.0f ) );
	uniforms->viewHalfDist.Set( idMath::Fmax( r_softShadowsViewHalfDist.GetFloat(), 0.0f ) );
	uniforms->wedgeFallbackInner.Set( r_softShadowsWedgeFallbackInner.GetFloat() );
	uniforms->wedgeDebug.Set( r_softShadowsWedgeDebug.GetInteger() );
	uniforms->softShadowsRadius.Set( r_softShadowsRadius.GetFloat() ); // for soft stencil and all shadow maps
	extern idCVar r_shadowMapDebug;
	uniforms->shadowMapDebug.Set( vLight->shadowMapPage.width > 0 ? r_shadowMapDebug.GetInteger() : 0 );

	PreparePoissonSamples();
}

void InteractionStage::SetupLightProperties( drawInteraction_t *inter, const viewLight_t *vLight, const shaderStage_t *lightStage, const drawSurf_t *surf )
{
	const idMaterial *lightShader = vLight->lightShader;
	inter->cubicLight = lightShader->IsCubicLight(); // nbohr1more #3881: cubemap lights
	inter->ambientLight = lightShader->IsAmbientLight();

	idPlane lightProject[4];
	R_GlobalPlaneToLocal( surf->space->modelMatrix, vLight->lightProject[0], lightProject[0] );
	R_GlobalPlaneToLocal( surf->space->modelMatrix, vLight->lightProject[1], lightProject[1] );
	R_GlobalPlaneToLocal( surf->space->modelMatrix, vLight->lightProject[2], lightProject[2] );
	R_GlobalPlaneToLocal( surf->space->modelMatrix, vLight->lightProject[3], lightProject[3] );
	memcpy( inter->lightProjection, lightProject, sizeof( inter->lightProjection ) );

	idMat4 lightTexMatrix = vLight->GetTextureMatrix( lightStage );
	// stgatilov: we no longer merge two transforms together, since we need light-volume coords in fragment shader
	inter->lightTextureMatrix[0] = lightTexMatrix[0];
	inter->lightTextureMatrix[1] = lightTexMatrix[1];

	// backEnd.lightScale is calculated so that lightColor[] will never exceed
	// tr.backEndRendererMaxLight
	inter->lightColor = vLight->GetStageColor( lightStage );
	inter->lightColor.ToVec3() *= backEnd.lightScale;
}

void InteractionStage::ProcessSingleSurface( const viewLight_t *vLight, const shaderStage_t *lightStage, const drawSurf_t *surf, int lightFlags ) {
	const idMaterial	*material = surf->material;
	const float			*surfaceRegs = surf->shaderRegisters;

	if ( !surf->ambientCache.IsValid() ) {
		return;
	}

	extern idCVar r_materialNewParse;
	if ( r_materialNewParse.GetBool() ) {
		for ( int g = 0; g < material->GetNumInteractionGroups(); g++ ) {
			drawInteraction_t inter = {};
			inter.surf = surf;
			SetupLightProperties( &inter, vLight, lightStage, surf );

			int beg = material->GetInteractionGroupStart( g );
			int end = material->GetInteractionGroupEnd( g );

			// force flickering if several stages of same kind are enabled in one interaction group
			// now that artists can partition stages into groups explicitly, make sure they don't rely on some specific rule
			bool backwards = backEnd.frameCount % 2 == 0;
			int step = ( backwards ? -1 : 1 );
			if ( backwards ) {
				idSwap( beg, end );
				beg--; end--;
			}

			for ( int s = beg; s != end; s += step ) {
				const shaderStage_t	*surfaceStage = material->GetStage( s );
				if ( !surf->IsStageEnabled( surfaceStage ) )
					continue;

				void R_SetDrawInteraction( const shaderStage_t *surfaceStage, const float *surfaceRegs, idImage **image, idVec4 matrix[2], float color[4] );

				if ( surfaceStage->lighting == SL_BUMP && !r_skipBump.GetBool() ) {
					R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.bumpImage, inter.bumpMatrix, NULL );
				}

				if ( surfaceStage->lighting == SL_PARALLAX && !r_skipParallax.GetBool() ) {
					R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.parallaxImage, inter.parallaxMatrix, NULL );
					inter.parallax = *surfaceStage->parallax;

					if ( inter.parallax.heightMinReg >= 0 )
						inter.parallax.heightMin = surfaceRegs[inter.parallax.heightMinReg];
					if ( inter.parallax.heightMaxReg >= 0 )
						inter.parallax.heightMax = surfaceRegs[inter.parallax.heightMaxReg];

					if ( inter.parallax.shadowSoftnessReg >= 0 ) {
						inter.parallax.shadowSoftness = surfaceRegs[inter.parallax.shadowSoftnessReg];
					} else {
						// default value = 3 * height_step
						inter.parallax.shadowSoftness = 3.0f * (inter.parallax.heightMax - inter.parallax.heightMin) / inter.parallax.shadowSteps;
					}
				}

				if ( surfaceStage->lighting == SL_DIFFUSE && !r_skipDiffuse.GetBool() ) {
					R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.diffuseImage,
						inter.diffuseMatrix, inter.diffuseColor.ToFloatPtr() );
					inter.diffuseColor[0] *= inter.lightColor[0];
					inter.diffuseColor[1] *= inter.lightColor[1];
					inter.diffuseColor[2] *= inter.lightColor[2];
					inter.diffuseColor[3] *= inter.lightColor[3];
					inter.vertexColor = surfaceStage->vertexColor;
				}

				// nbohr1more: #4292 nospecular fix
				if ( surfaceStage->lighting == SL_SPECULAR && !r_skipSpecular.GetBool() && !vLight->noSpecular ) {
					R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.specularImage,
						inter.specularMatrix, inter.specularColor.ToFloatPtr() );
					inter.specularColor[0] *= inter.lightColor[0];
					inter.specularColor[1] *= inter.lightColor[1];
					inter.specularColor[2] *= inter.lightColor[2];
					inter.specularColor[3] *= inter.lightColor[3];
					inter.vertexColor = surfaceStage->vertexColor;
				}
			}

			// without diffuse and specular textures, this render will have no visible effect
			// we need to avoid it, since otherwise animated textures (with 60+ if-ed stages) will be slow as hell
			if (!inter.diffuseImage && !inter.specularImage)
				continue;

			PrepareDrawCommand( &inter, lightFlags );
		}
	}
	else {
		drawInteraction_t	inter;
		inter.surf = surf;
		SetupLightProperties( &inter, vLight, lightStage, surf );

		auto ClearInter = [&inter]() {
			inter.bumpImage = NULL;
			inter.specularImage = NULL;
			inter.diffuseImage = NULL;
			inter.parallaxImage = NULL;
			inter.diffuseColor[0] = inter.diffuseColor[1] = inter.diffuseColor[2] = inter.diffuseColor[3] = 0;
			inter.specularColor[0] = inter.specularColor[1] = inter.specularColor[2] = inter.specularColor[3] = 0;
		};
		ClearInter();

		// go through the individual stages
		for ( int surfaceStageNum = 0; surfaceStageNum < material->GetNumStages(); surfaceStageNum++ ) {
			const shaderStage_t	*surfaceStage = material->GetStage( surfaceStageNum );

			if ( !surf->IsStageEnabled( surfaceStage ) )
				continue;


			void R_SetDrawInteraction( const shaderStage_t *surfaceStage, const float *surfaceRegs, idImage **image, idVec4 matrix[2], float color[4] );

			switch ( surfaceStage->lighting ) {
			case SL_AMBIENT: {
				// ignore ambient stages while drawing interactions
				break;
			}
			case SL_BUMP: {				
				if ( !r_skipBump.GetBool() ) {
					PrepareDrawCommand( &inter, lightFlags ); // draw any previous interaction
					ClearInter();
					R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.bumpImage, inter.bumpMatrix, NULL );
				}
				break;
			}
			case SL_PARALLAX: {				
				if ( !r_skipParallax.GetBool() ) {
					if ( inter.parallaxImage ) {
						PrepareDrawCommand( &inter, lightFlags );
						ClearInter();
					}
					R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.parallaxImage, inter.parallaxMatrix, NULL );
					inter.parallax = *surfaceStage->parallax;

					if ( inter.parallax.heightMinReg >= 0 )
						inter.parallax.heightMin = surfaceRegs[inter.parallax.heightMinReg];
					if ( inter.parallax.heightMaxReg >= 0 )
						inter.parallax.heightMax = surfaceRegs[inter.parallax.heightMaxReg];

					if ( inter.parallax.shadowSoftnessReg >= 0 ) {
						inter.parallax.shadowSoftness = surfaceRegs[inter.parallax.shadowSoftnessReg];
					} else {
						// default value = 3 * height_step
						inter.parallax.shadowSoftness = 3.0f * (inter.parallax.heightMax - inter.parallax.heightMin) / inter.parallax.shadowSteps;
					}
				}
				break;
			}
			case SL_DIFFUSE: {
				if ( inter.diffuseImage ) {
					PrepareDrawCommand( &inter, lightFlags );
					ClearInter();
				}
				R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.diffuseImage,
									  inter.diffuseMatrix, inter.diffuseColor.ToFloatPtr() );
				inter.diffuseColor[0] *= inter.lightColor[0];
				inter.diffuseColor[1] *= inter.lightColor[1];
				inter.diffuseColor[2] *= inter.lightColor[2];
				inter.diffuseColor[3] *= inter.lightColor[3];
				inter.vertexColor = surfaceStage->vertexColor;
				break;
			}
			case SL_SPECULAR: {
				// nbohr1more: #4292 nospecular and nodiffuse fix
				if ( vLight->noSpecular ) {
					break;
				}
				if ( inter.specularImage ) {
					PrepareDrawCommand( &inter, lightFlags );
					ClearInter();
				}
				R_SetDrawInteraction( surfaceStage, surfaceRegs, &inter.specularImage,
									  inter.specularMatrix, inter.specularColor.ToFloatPtr() );
				inter.specularColor[0] *= inter.lightColor[0];
				inter.specularColor[1] *= inter.lightColor[1];
				inter.specularColor[2] *= inter.lightColor[2];
				inter.specularColor[3] *= inter.lightColor[3];
				inter.vertexColor = surfaceStage->vertexColor;
				break;
			}
			}
		}

		// draw the final interaction
		PrepareDrawCommand( &inter, lightFlags );
	}
}

void InteractionStage::PrepareDrawCommand( drawInteraction_t *din, int flags ) {
	if ( !din->bumpImage ) {
		extern idCVar r_materialNewParse;
		if ( !r_skipBump.GetBool() && !r_materialNewParse.GetBool() )
			return;
		din->bumpImage = globalImages->flatNormalMap;		
	}

	bool enableParallax = true;
	if ( !din->parallaxImage ) {
		din->parallaxImage = globalImages->blackImage;
		enableParallax = false;
	}

	if ( !din->diffuseImage || r_skipDiffuse.GetBool() ) {
		din->diffuseImage = globalImages->blackImage;
	}

	if ( !din->specularImage || r_skipSpecular.GetBool() ) {
		din->specularImage = globalImages->blackImage;
	}

	// bind new material textures
	GL_SelectTexture( TU_NORMAL );
	din->bumpImage->Bind();
	GL_SelectTexture( TU_DIFFUSE );
	din->diffuseImage->Bind();
	GL_SelectTexture( TU_SPECULAR );
	din->specularImage->Bind();
	GL_SelectTexture( TU_PARALLAX );
	din->parallaxImage->Bind();

	uniforms->parallaxHeightScale.Set( din->parallax.heightMin, din->parallax.heightMax );
	uniforms->parallaxGrazingAngle.Set( din->parallax.grazingAngle );
	uniforms->parallaxShadowSoftness.Set( din->parallax.shadowSoftness );
	int shadowSteps = ( din->surf->dsFlags & DSF_BLOCK_SELF_SHADOWS ? 0 : din->parallax.shadowSteps );
	uniforms->parallaxIterations.Set( din->parallax.linearSteps, din->parallax.refineSteps, shadowSteps );
	if ( din->parallax.offsetExternalShadows )
		flags |= SFL_INTERACTION_PARALLAX_OFFSET_EXTERNAL_SHADOWS;

	vertexCache.VertexPosition( din->surf->ambientCache );

	uniforms->modelMatrix.Set( din->surf->space->modelMatrix );
	uniforms->modelViewMatrix.Set( din->surf->space->modelViewMatrix );

	idVec4 matIdentity[2] = { idVec4(1, 0, 0, 0), idVec4(0, 1, 0, 0) };
	idVec4 matZero[2] = { idVec4(0, 0, 0, 0), idVec4(0, 0, 0, 0) };	// TODO: remove this hack when "r_materialNewParse 0" is dead
	bool nontrivialMatrix = false;
	for ( const idVec4 *matr : { din->bumpMatrix, din->parallaxMatrix, din->diffuseMatrix, din->specularMatrix } ) {
		if ( memcmp( matr, matIdentity, sizeof(matIdentity) ) != 0 && memcmp( matr, matZero, sizeof(matZero) ) != 0 )
			nontrivialMatrix = true;
	}
	if ( nontrivialMatrix )
		flags |= SFL_SURFACE_HAS_TEXTURE_MATRIX;

	uniforms->bumpMatrix.SetArray( 2, (float*)din->bumpMatrix );
	uniforms->parallaxMatrix.SetArray( 2, (float*)din->parallaxMatrix );
	uniforms->diffuseMatrix.SetArray( 2, (float*)din->diffuseMatrix );
	uniforms->specularMatrix.SetArray( 2, (float*)din->specularMatrix );

	uniforms->lightProjectionFalloff.Set( (float*)din->lightProjection );
	uniforms->lightTextureMatrix.SetArray( 2, (float*)din->lightTextureMatrix );
	switch ( din->vertexColor ) {
	case SVC_IGNORE:
		uniforms->colorModulate.Set( 0, 0, 0, 0 );
		uniforms->colorAdd.Set( 1, 1, 1, 1 );
		break;
	case SVC_MODULATE:
		uniforms->colorModulate.Set( 1, 1, 1, 1 );
		uniforms->colorAdd.Set( 0, 0, 0, 0 );
		break;
	case SVC_INVERSE_MODULATE:
		uniforms->colorModulate.Set( -1, -1, -1, -1 );
		uniforms->colorAdd.Set( 1, 1, 1, 1 );
		break;
	}
	uniforms->diffuseColor.Set( din->diffuseColor );
	uniforms->specularColor.Set( din->specularColor );
	flags |= SFL_SURFACE_HAS_DIFFUSE_TEXTURE;
	flags |= SFL_SURFACE_HAS_SPECULAR_TEXTURE;
	if ( din->bumpImage )
		flags |= SFL_SURFACE_HAS_NORMAL_TEXTURE;
	if ( enableParallax )
		flags |= SFL_SURFACE_HAS_PARALLAX_TEXTURE;
	if ( din->bumpImage->internalFormat == GL_COMPRESSED_RG_RGTC2 )
		flags |= SFL_SURFACE_NORMAL_TEXTURE_RGTC;
	if ( r_useBumpmapLightTogglingFix.GetBool() && !din->surf->material->ShouldCreateBackSides() )
		flags |= SFL_INTERACTION_BUMPMAP_LIGHT_TOGGLING_FIX;

	if ( flags & SFL_INTERACTION_SHADOW_MAP_CONTACT ) {
		extern idCVar r_shadowMapContactWorldOnly;
		int worldMode = r_shadowMapContactWorldOnly.GetInteger();
		if ( worldMode > 0 ) {
			int worldMask = ( worldMode >= 2 ) ? DSF_WORLD_GEOMETRY : ( DSF_WORLD_GEOMETRY | DSF_INLINE_MAP_MODEL );
			if ( !( din->surf->dsFlags & worldMask ) ) {
				flags &= ~SFL_INTERACTION_SHADOW_MAP_CONTACT;
			}
		}
	}

	uniforms->flags.Set( flags );

	RB_DrawElementsWithCounters( din->surf, DCK_INTERACTION );
}

static void AddPoissonDiskSamples( idList<idVec2> &pts, float dist ) {
	static const int MaxFailStreak = 1000;
	idRandom rnd;
	int fails = 0;
	while ( 1 ) {
		idVec2 np;
		np.x = rnd.CRandomFloat();
		np.y = rnd.CRandomFloat();
		if ( np.LengthFast() > 1.0f ) {
			continue;
		}
		bool ok = true;
		for ( int i = 0; ok && i < pts.Num(); i++ ) {
			if ( (pts[i] - np).LengthFast() < dist ) {
				ok = false;
			}
		}
		if ( !ok ) {
			fails++;
			if ( fails == MaxFailStreak ) {
				break;
			}
		} else {
			pts.Append( np );
		}
	}
}

static void GeneratePoissonDiskSampling( idList<idVec2> &pts, int wantedCount ) {
	pts.Clear();
	pts.Append( idVec2( 0, 0 ) );
	if (wantedCount >= 12) {
		//pre-generate vertices of perfect hexagon
		for ( int i = 0; i < 6; i++ ) {
			float ang = 0.3f + idMath::TWO_PI * i / 6;
			float c, s;
			idMath::SinCos( ang, s, c );
			pts.Append( idVec2( c, s ) );
		}
	}
	float dist = idMath::Sqrt( 2.0f / wantedCount );
	int fixedK = pts.Num();
	do {
		pts.Resize( fixedK );
		AddPoissonDiskSamples( pts, dist );
		dist *= 0.9f;
	} while ( pts.Num() - 1 < wantedCount );
	idSwap( pts[0], pts[wantedCount] );
	pts.Resize( wantedCount );
}

struct PoissonSamplesUniforms : GLSLUniformGroup {
	UNIFORM_GROUP_DEF( PoissonSamplesUniforms )
	DEFINE_UNIFORM( vec2, softShadowsSamples/*[???]*/ )
	DEFINE_UNIFORM( int, softShadowsDiskMaps )
	DEFINE_UNIFORM( int, softShadowsDiskStencil )
	DEFINE_UNIFORM( float, softShadowsDiskMinNarrowR2 )
};

extern idCVar r_softShadowsDisk;	// defined below
// squared radius of the k-th innermost sample (k = SSABSS_MIN_NARROW_SAMPLES of tdm_shadowstencilsoft.glsl, or all samples if there are fewer)
static float PoissonMinNarrowR2( const idList<idVec2> &pts ) {
	const int minNarrowSamples = 12;
	const int n = pts.Num();
	if ( n <= 0 ) {
		return 1.0f;
	}
	std::vector<float> r2( n );
	for ( int i = 0; i < n; i++ ) {
		r2[i] = pts[i].LengthSqr();
	}
	const int k = idMath::Imin( minNarrowSamples, n );
	std::nth_element( r2.begin(), r2.begin() + ( k - 1 ), r2.end() );
	return r2[k - 1];
}

// r_softShadowsDisk resolved for each kind of filter: 0 = precomputed Poisson disk, 1 = Vogel disk generated in the shader
static int SoftShadowsDiskForMaps() {
	return r_softShadowsDisk.GetInteger() == 2 ? 1 : 0;
}
static int SoftShadowsDiskForStencil() {
	return r_softShadowsDisk.GetInteger() == 1 ? 0 : 1;
}

void InteractionStage::PreparePoissonSamples() {
	int sampleK = r_softShadowsQuality.GetInteger();
	if ( sampleK > 0 && poissonSamples.Num() != sampleK ) {
		GeneratePoissonDiskSampling( poissonSamples, sampleK );
	}
	PoissonSamplesUniforms *samplesUniforms = interactionShader->GetUniformGroup<PoissonSamplesUniforms>();
	samplesUniforms->softShadowsSamples.SetArray( sampleK, (float*)poissonSamples.Ptr() );
	samplesUniforms->softShadowsDiskMaps.Set( SoftShadowsDiskForMaps() );
	samplesUniforms->softShadowsDiskStencil.Set( SoftShadowsDiskForStencil() );
	samplesUniforms->softShadowsDiskMinNarrowR2.Set( PoissonMinNarrowR2( poissonSamples ) );
}


//=============================================================================================================
// Screen-space soft shadows for shadow maps
//=============================================================================================================

idCVar r_shadowMapScreenSoft(
	"r_shadowMapScreenSoft", "0", CVAR_RENDERER | CVAR_BOOL | CVAR_ARCHIVE,
	"Shadow maps: soften shadows in screen space, with the same SSABSS filter as the soft stencil shadows (Zheng & Saito 2011) instead of "
	"the light-space filter. A mask pass finds the hard shadow and the exact distance to the blocker from the shadow map. "
	"Only static world surfaces (entities, parallax-offset shadows and volumetric light keep the light-space filter). Needs r_softShadowsQuality > 0."
);

idCVar r_softShadowsDisk(
	"r_softShadowsDisk", "0", CVAR_RENDERER | CVAR_INTEGER | CVAR_ARCHIVE,
	"Sample disk of the soft shadow filters: 0 = the default of each filter (stencil / screen-space soft shadows: golden angle Vogel disk generated in the shader, shadow maps: precomputed Poisson disk), "
	"1 = precomputed Poisson disk everywhere, 2 = Vogel disk everywhere. Takes effect immediately, no shader edit needed", 0, 2
);
idCVar r_shadowMapScreenSoftSearch(
	"r_shadowMapScreenSoftSearch", "2", CVAR_RENDERER | CVAR_FLOAT | CVAR_ARCHIVE,
	"r_shadowMapScreenSoft: scale of the angle of the blocker search of the mask pass. A pixel where the search finds nothing is treated as lit, so a too small search cut the lit side "
	"of wide penumbras (captures: maps were 0.65 of the wedge width at large gaps although the gap was exact)" );
idCVar r_shadowMapScreenSoftTaps(
	"r_shadowMapScreenSoftTaps", "8", CVAR_RENDERER | CVAR_INTEGER | CVAR_ARCHIVE,
	"r_shadowMapScreenSoft: number of shadow map taps of the blocker search per pixel (capped by r_softShadowsQuality). The penumbra itself is filtered in screen space, "
	"so the search can be sparse (the pattern is rotated per pixel). Lower = faster."
);
idCVar r_shadowMapScreenSoftDebug(
	"r_shadowMapScreenSoftDebug", "0", CVAR_RENDERER | CVAR_INTEGER,
	"r_shadowMapScreenSoft debug: the world shadow term is replaced by 1 = hard shadow of the mask pass, 2 = blocker gap (white = 50 units, black = none), "
	"3 = pixels skipped by the early-out (white), 0 = off"
);

namespace {
	struct ScreenSoftMaskUniforms : GLSLUniformGroup {
		UNIFORM_GROUP_DEF( ScreenSoftMaskUniforms )
		DEFINE_UNIFORM( sampler, depthTexture )
		DEFINE_UNIFORM( mat4, projectionMatrix )
		DEFINE_UNIFORM( mat4, viewToWorld )
		DEFINE_UNIFORM( vec3, globalLightOrigin )
		DEFINE_UNIFORM( sampler, shadowMap )
		DEFINE_UNIFORM( vec4, shadowRect )
		DEFINE_UNIFORM( float, softShadowsRadius )
		DEFINE_UNIFORM( int, softShadowsQuality )
		DEFINE_UNIFORM( int, cullFront )
		DEFINE_UNIFORM( float, softShadowsFilter )
		DEFINE_UNIFORM( float, lightRadiusScale )
		DEFINE_UNIFORM( float, shadowMapMinAngle )
		DEFINE_UNIFORM( float, shadowMapSearchScale )
		DEFINE_UNIFORM( float, shadowMapMinBlurTexels )
	};
	struct ScreenSoftFilterUniforms : GLSLUniformGroup {
		UNIFORM_GROUP_DEF( ScreenSoftFilterUniforms )
		DEFINE_UNIFORM( sampler, maskTexture )
		DEFINE_UNIFORM( sampler, depthTexture )
		DEFINE_UNIFORM( mat4, projectionMatrix )
		DEFINE_UNIFORM( vec3, lightPosView )
		DEFINE_UNIFORM( float, softRadius )
		DEFINE_UNIFORM( int, softQuality )
		DEFINE_UNIFORM( float, lightRadiusScale )
		DEFINE_UNIFORM( float, stencilSoftMaxBlur )
		DEFINE_UNIFORM( float, ssabssMinAngle )
		DEFINE_UNIFORM( float, ssabssMinBlurPx )
		DEFINE_UNIFORM( float, ssabssBlurQuad )
		DEFINE_UNIFORM( float, ssabssOverlapDarken )
		DEFINE_UNIFORM( float, ssabssBlockerSteps )
		DEFINE_UNIFORM( float, ssabssBlockerCone )
		DEFINE_UNIFORM( float, ssabssBlockerBias )
		DEFINE_UNIFORM( float, ssabssFallback )
		DEFINE_UNIFORM( float, ssabssFarBlend )
		DEFINE_UNIFORM( int, debugMode )
		DEFINE_UNIFORM( vec4, region )
		DEFINE_UNIFORM( float, penumbraCapScale )
		DEFINE_UNIFORM( float, ssabssWidthScale )
		DEFINE_UNIFORM( float, viewHalfDist )
	};
}

void InteractionStage::ShutdownScreenSoft() {
	if ( maskFbo ) {
		maskFbo->Destroy();
		maskFbo = nullptr;
	}
	if ( softFbo ) {
		softFbo->Destroy();
		softFbo = nullptr;
	}
	if ( maskImage ) {
		maskImage->PurgeImage();
		maskImage = nullptr;
	}
	if ( softImage ) {
		softImage->PurgeImage();
		softImage = nullptr;
	}
	maskShader = filterShader = nullptr;
	screenSoftWidth = screenSoftHeight = -1;
	screenSoftReady = false;
}

void InteractionStage::InitScreenSoft( int width, int height ) {
	ShutdownScreenSoft();

	maskImage = globalImages->ImageScratch( "Shadow Map Screen Soft Mask" );
	maskFbo = frameBuffers->CreateFromGenerator( "shadowmap_screen_mask",
		[this, width, height]( FrameBuffer *fbo ) {
			maskImage->GenerateAttachment( width, height, GL_RG16F, GL_NEAREST, GL_CLAMP_TO_EDGE, 0 );
			fbo->Init( width, height );
			fbo->AddColorRenderTexture( 0, maskImage, 0 );
		}
	);
	softImage = globalImages->ImageScratch( "Shadow Map Screen Soft Result" );
	softFbo = frameBuffers->CreateFromGenerator( "shadowmap_screen_soft",
		[this, width, height]( FrameBuffer *fbo ) {
			softImage->GenerateAttachment( width, height, GL_RG16F, GL_NEAREST, GL_CLAMP_TO_EDGE, 0 );
			fbo->Init( width, height );
			fbo->AddColorRenderTexture( 0, softImage, 0 );
		}
	);
	// make sure FBO generators are called now, so that the image data is allocated
	maskFbo->Bind();
	softFbo->Bind();
	frameBuffers->currentRenderFbo->Bind();

	maskShader = programManager->LoadFromFiles( "shadowmap_screen_mask", "fullscreen_tri.vert.glsl", "stages/shadow_mask/shadow_mask.frag.glsl" );
	filterShader = programManager->LoadFromFiles( "shadowmap_screen_filter", "fullscreen_tri.vert.glsl", "stages/shadow_mask/shadow_filter.frag.glsl" );
	screenSoftWidth = width;
	screenSoftHeight = height;
}

bool InteractionStage::FillScreenSoftShadow( const viewDef_t *viewDef, const viewLight_t *vLight ) {
	if ( !r_shadowMapScreenSoft.GetBool() || vLight->shadowMapPage.width <= 0 || vLight->lightShader->IsAmbientLight() )
		return false;
	if ( viewDef->IsLightGem() || r_softShadowsQuality.GetInteger() <= 0 || vLight->noShadows || !vLight->lightShader->LightCastsShadows() )
		return false;
	if ( !vLight->globalShadows && !vLight->localShadows )
		return false;
	if ( !R_EarlyDepthAvailable( viewDef ) )
		return false;
	const int width = frameBuffers->currentRenderFbo->Width();
	const int height = frameBuffers->currentRenderFbo->Height();
	if ( width <= 0 || height <= 0 )
		return false;
	TRACE_GL_SCOPE( "ShadowMapScreenSoft" );

	if ( !maskFbo || !softFbo || screenSoftWidth != width || screenSoftHeight != height )
		InitScreenSoft( width, height );
	if ( !maskFbo || !softFbo || !maskShader || !filterShader )
		return false;

	// light scissor in pixels of the buffers (scissors are in VidSize)
	const idScreenRect &sc = vLight->scissorRect;
	int x = sc.x1 * width / glConfig.vidWidth - 1;
	int y = sc.y1 * height / glConfig.vidHeight - 1;
	int w = sc.GetWidth() * width / glConfig.vidWidth + 4;
	int h = sc.GetHeight() * height / glConfig.vidHeight + 4;
	x = idMath::Imax( x, 0 );
	y = idMath::Imax( y, 0 );
	w = idMath::Imin( w, width - x );
	h = idMath::Imin( h, height - y );
	if ( w <= 0 || h <= 0 )
		return false;

	GL_State( GLS_DEPTHFUNC_ALWAYS );
	GL_Cull( CT_TWO_SIDED );
	qglEnable( GL_SCISSOR_TEST );

	// the same shadow rectangle as in ChooseInteractionProgram
	idVec4 rect( vLight->shadowMapPage.x, vLight->shadowMapPage.y, 0, vLight->shadowMapPage.width - 1 );
	rect.ToVec2() = ( rect.ToVec2() * 2 + idVec2( 1, 1 ) ) / ( 2 * 6 * r_shadowMapSize.GetInteger() );
	rect.w /= 6 * r_shadowMapSize.GetFloat();

	extern idCVar r_softShadowsFilter, r_softShadowsWedgeMinAngle, r_shadowMapMinBlurTexels, r_stencilSoftMaxBlur;
	extern idCVarBool r_shadowMapCullFront;
	extern idCVar r_softShadowsWedgeRadiusScale, r_softShadowsScreenMinBlurPx, r_softShadowsScreenBlurQuad, r_softShadowsOverlapDarken, r_softShadowsScreenFallback, r_softShadowsScreenFarBlend, r_softShadowsBlockerSteps, r_softShadowsBlockerCone, r_softShadowsBlockerBias, r_softShadowsWedgeMinAngle, r_softShadowsPenumbraCap, r_softShadowsViewHalfDist, r_stencilSoftWidthScale, r_shadowMapScreenSoftWidthScale;

	// pass 1: hard shadow + blocker gap
	GL_SelectTexture( TU_SHADOW_DEPTH );
	globalImages->currentDepthImage->Bind();
	GL_SelectTexture( TU_SHADOW_MAP );
	globalImages->shadowAtlas->Bind();

	maskFbo->BindDraw();
	qglViewport( 0, 0, width, height );
	qglScissor( x, y, w, h );
	maskShader->Activate();
	{
		ScreenSoftMaskUniforms *mu = maskShader->GetUniformGroup<ScreenSoftMaskUniforms>();
		mu->depthTexture.Set( TU_SHADOW_DEPTH );
		mu->shadowMap.Set( TU_SHADOW_MAP );
		mu->projectionMatrix.Set( viewDef->projectionMatrix );
		idMat4 viewToWorld = idMat4::FromGL( viewDef->worldSpace.modelViewMatrix );
		viewToWorld.InverseSelf();
		mu->viewToWorld.Set( viewToWorld );
		mu->globalLightOrigin.Set( vLight->globalLightOrigin );
		mu->shadowRect.Set( rect );
		mu->softShadowsRadius.Set( r_softShadowsRadius.GetFloat() );
		const int maskTaps = idMath::ClampInt( 1, r_softShadowsQuality.GetInteger(), idMath::Imax( r_shadowMapScreenSoftTaps.GetInteger(), 1 ) );
		mu->softShadowsQuality.Set( maskTaps );
		mu->cullFront.Set( r_shadowMapCullFront.GetBool() ? 1 : 0 );
		mu->softShadowsFilter.Set( r_softShadowsFilter.GetInteger() );
		mu->lightRadiusScale.Set( r_softShadowsWedgeRadiusScale.GetFloat() );
		mu->shadowMapMinAngle.Set( idMath::Fmax( r_softShadowsWedgeMinAngle.GetFloat(), 0.0f ) );
		extern idCVar r_shadowMapScreenSoftSearch;
		mu->shadowMapSearchScale.Set( r_shadowMapScreenSoftSearch.GetFloat() );
		mu->shadowMapMinBlurTexels.Set( r_shadowMapMinBlurTexels.GetFloat() );
		PoissonSamplesUniforms *pu = maskShader->GetUniformGroup<PoissonSamplesUniforms>();
		if ( maskPoisson.Num() != maskTaps )
			GeneratePoissonDiskSampling( maskPoisson, maskTaps );
		pu->softShadowsSamples.SetArray( maskTaps, (float*)maskPoisson.Ptr() );
		pu->softShadowsDiskMaps.Set( SoftShadowsDiskForMaps() );
		pu->softShadowsDiskStencil.Set( SoftShadowsDiskForStencil() );
	}
	RB_DrawFullScreenTri();

	// pass 2: SSABSS filter of the mask
	GL_SelectTexture( TU_SHADOW_STENCIL );
	maskImage->Bind();
	softFbo->BindDraw();
	qglViewport( 0, 0, width, height );
	qglScissor( x, y, w, h );
	filterShader->Activate();
	{
		ScreenSoftFilterUniforms *fu = filterShader->GetUniformGroup<ScreenSoftFilterUniforms>();
		fu->maskTexture.Set( TU_SHADOW_STENCIL );
		fu->depthTexture.Set( TU_SHADOW_DEPTH );
		fu->projectionMatrix.Set( viewDef->projectionMatrix );
		idVec3 lightPosView;
		R_LocalPointToGlobal( viewDef->worldSpace.modelViewMatrix, vLight->globalLightOrigin, lightPosView );
		fu->lightPosView.Set( lightPosView );
		fu->softRadius.Set( r_softShadowsRadius.GetFloat() );
		fu->softQuality.Set( r_softShadowsQuality.GetInteger() );
		fu->lightRadiusScale.Set( r_softShadowsWedgeRadiusScale.GetFloat() );
		fu->stencilSoftMaxBlur.Set( r_stencilSoftMaxBlur.GetFloat() );
		fu->ssabssMinAngle.Set( idMath::Fmax( r_softShadowsWedgeMinAngle.GetFloat(), 0.0f ) );
		fu->ssabssMinBlurPx.Set( idMath::Fmax( r_softShadowsScreenMinBlurPx.GetFloat(), 0.0f ) );
		fu->ssabssBlurQuad.Set( idMath::ClampFloat( 0.0f, 1.0f, r_softShadowsScreenBlurQuad.GetFloat() ) );
		fu->ssabssOverlapDarken.Set( idMath::Fmax( r_softShadowsOverlapDarken.GetFloat(), 0.0f ) );
		fu->ssabssBlockerSteps.Set( r_softShadowsBlockerSteps.GetFloat() );
		fu->ssabssBlockerCone.Set( r_softShadowsBlockerCone.GetFloat() );
		fu->ssabssBlockerBias.Set( r_softShadowsBlockerBias.GetFloat() );
		fu->ssabssFallback.Set( idMath::Fmax( r_softShadowsScreenFallback.GetFloat(), 0.0f ) );
		fu->ssabssFarBlend.Set( idMath::ClampFloat( 0.0f, 1.0f, r_softShadowsScreenFarBlend.GetFloat() ) );
		fu->debugMode.Set( r_shadowMapScreenSoftDebug.GetInteger() );
		fu->ssabssWidthScale.Set( idMath::Fmax( r_shadowMapScreenSoftWidthScale.GetFloat(), 0.0f ) );
		fu->penumbraCapScale.Set( idMath::Fmax( r_softShadowsPenumbraCap.GetFloat(), 0.0f ) );
		fu->viewHalfDist.Set( idMath::Fmax( r_softShadowsViewHalfDist.GetFloat(), 0.0f ) );
		fu->region.Set( (float)x, (float)y, (float)( x + w - 1 ), (float)( y + h - 1 ) );

		// the SSABSS filter takes the sample disk from the same uniforms as the interaction programs (the Poisson disk is needed with r_softShadowsDisk 1)
		const int filterTaps = r_softShadowsQuality.GetInteger();
		PoissonSamplesUniforms *fp = filterShader->GetUniformGroup<PoissonSamplesUniforms>();
		if ( filterTaps > 0 ) {
			if ( poissonSamples.Num() != filterTaps )
				GeneratePoissonDiskSampling( poissonSamples, filterTaps );
			fp->softShadowsSamples.SetArray( filterTaps, (float*)poissonSamples.Ptr() );
		}
		fp->softShadowsDiskMaps.Set( SoftShadowsDiskForMaps() );
		fp->softShadowsDiskStencil.Set( SoftShadowsDiskForStencil() );
		fp->softShadowsDiskMinNarrowR2.Set( PoissonMinNarrowR2( poissonSamples ) );
	}
	RB_DrawFullScreenTri();

	// restore state
	GL_Cull( CT_FRONT_SIDED );
	frameBuffers->currentRenderFbo->Bind();
	FB_ApplyViewport();
	FB_ApplyScissor();
	GLSLProgram::Deactivate();
	return true;
}
