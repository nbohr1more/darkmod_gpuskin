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
#include "renderer/backend/stages/ShadowMapStage.h"
#include "renderer/backend/RenderBackend.h"
#include "renderer/backend/FrameBuffer.h"
#include "renderer/backend/FrameBufferManager.h"
#include "renderer/backend/GLSLUniforms.h"
#include "renderer/backend/GLSLProgramManager.h"

idCVar r_shadowMapCullFront(
	"r_shadowMapCullFront", "0", CVAR_ARCHIVE | CVAR_RENDERER | CVAR_INTEGER,
	"Cull front faces in shadow maps (shadow maps hold back faces, fewer self-shadow artifacts)\n"
	"0 - off, 1 - all geometry (contact leaks at world creases)\n"
	"2 - only models (func_static / moveable models, AI, items): worldspawn and brush/patch entities keep both faces\n"
	"3 - like 2, plus brush/patch entities (inline func_static, movers, doors): only worldspawn keeps both faces\n"
	"In modes 2 and 3 the lighting shader uses its normal bias, so the world cannot leak at creases",
	0, 3, idCmdSystem::ArgCompletion_Integer<0, 3>
);
idCVar r_shadowMapCullFrontPull(
	"r_shadowMapCullFrontPull", "2.0", CVAR_ARCHIVE | CVAR_RENDERER | CVAR_FLOAT,
	"With r_shadowMapCullFront 2 or 3: the back faces held in the shadow map are moved towards the light by this multiple of the shadow map depth error margin "
	"(at normal incidence), so that surfaces touching a model (floor under a coin, crate under a candle) are shadowed instead of leaking. "
	"Too high: thin models (coins, glass) shadow themselves; too low: light leaks at contact. 0 = off.",
	0.0f, 20.0f
);
bool R_EarlyDepthAvailable( const viewDef_t *viewDef ) {
	return !viewDef->IsLightGem() && !r_skipDepthCapture.GetBool()
		&& ( !viewDef->isSubview || viewDef->isXray || viewDef->isMirrorInverted ) && !viewDef->IsGuiRenderView()
		&& viewDef->renderWorld && !viewDef->renderWorld->mapName.IsEmpty();	// compass
}

idCVar r_shadowMapDebug(
	"r_shadowMapDebug", "0", CVAR_RENDERER | CVAR_INTEGER,
	"Debug views of shadow map lighting (colors of lights are added, so use a single light):\n"
	"0 - off\n"
	"1 - final shadow coefficient\n"
	"2 - decision of the central sample: black = shadow, white = lit, magenta = lit because shadow map texel is empty, red = lit but within error margin\n"
	"5 - error margin in shadow map texels (white = 50)\n"
	"6 - penumbra layers: red = wide pass lit, green = near pass lit, blue = separation of the near and wide blocker layers",
	0, 6, idCmdSystem::ArgCompletion_Integer<0, 6>
);
idCVar r_shadowMapSinglePass(
	"r_shadowMapSinglePass", "1", CVAR_ARCHIVE | CVAR_RENDERER | CVAR_BOOL,
	"1 - render shadow maps for all lights in a single pass"
);
idCVar r_shadowMapAlphaTested(
	"r_shadowMapAlphaTested", "1", CVAR_BOOL | CVAR_RENDERER | CVAR_ARCHIVE,
	"In case of alpha-tested material, apply alpha test to shadows too?\n"
	"Note: stencil shadows cannot work with alpha test."
);


struct ShadowMapStage::Uniforms : GLSLUniformGroup {
	UNIFORM_GROUP_DEF( Uniforms )
	DEFINE_UNIFORM( mat4, modelMatrix )
	DEFINE_UNIFORM( vec4, lightOrigin )
	DEFINE_UNIFORM( float, maxLightDistance )
	DEFINE_UNIFORM( float, alphaTest )
	DEFINE_UNIFORM( sampler, opaqueTexture )
	DEFINE_UNIFORM( mat4, textureMatrix )
	DEFINE_UNIFORM( float, depthScale )
};

ShadowMapStage::ShadowMapStage() {}

void ShadowMapStage::Init() {
	shadowMapShader = programManager->LoadFromFiles( "shadow_map", "stages/shadow_map/shadow_map.vert.glsl", "stages/shadow_map/shadow_map.frag.glsl" );
}

void ShadowMapStage::Shutdown() {}

void ShadowMapStage::Start( const viewDef_t *viewDef ) {
	GL_CheckErrors();
	frameBuffers->EnterShadowMap();

	GL_Cull( r_shadowMapCullFront.GetInteger() == 1 ? CT_BACK_SIDED : CT_TWO_SIDED );
	qglPolygonOffset( 0, 0 );
	qglEnable( GL_POLYGON_OFFSET_FILL );
	for ( int i = 0; i < 5; i++ ) {
		qglEnable( GL_CLIP_DISTANCE0 + i );
	}

	plainProgram = shadowMapShader;
	plainLightUniformsDirty = false;
	activeProgram = nullptr;
	SwitchProgram( plainProgram );
}

void ShadowMapStage::SwitchProgram( GLSLProgram *program ) {
	if ( program != activeProgram ) {
		activeProgram = program;
		program->Activate();
		uniforms = program->GetUniformGroup<Uniforms>();
		uniforms->opaqueTexture.Set( 0 );
	}
	if ( program == plainProgram && plainLightUniformsDirty ) {
		uniforms->lightOrigin.Set( currentLightOrigin );
		uniforms->maxLightDistance.Set( currentMaxLightDistance );
		plainLightUniformsDirty = false;
	}
}

bool ShadowMapStage::ShouldDrawLight( const viewLight_t *vLight, const DrawMask &mask ) {
	if ( vLight->noShadows ) {
		return false;
	}
	if ( mask.alpha ) {
		return vLight->shadows == LS_STENCIL && vLight->alphaShadowPage.width > 0 &&
			( mask.clear || mask.global && vLight->alphaShadows || mask.local && vLight->alphaLocalShadows );
	}
	if ( vLight->shadows != LS_MAPS) {
		return false;
	}
	if ( vLight->shadowMapPage.width == 0 ) {
		return false;
	}
	if ( !( mask.clear || mask.global && vLight->globalShadows || mask.local && vLight->localShadows ) ) {
		return false;
	}
	return true;
}

void ShadowMapStage::DrawLight( const viewLight_t *vLight, const DrawMask &mask ) {
	// thin alpha cards: front and back are the same depth, so cull-front would make them shadow themselves completely
	const int cullFrontMode = r_shadowMapCullFront.GetInteger();
	GL_Cull( mask.alpha ? CT_TWO_SIDED : ( cullFrontMode == 1 ? CT_BACK_SIDED : CT_TWO_SIDED ) );
	// modes 2, 3: decided per surface in DrawLightInteractions
	cullFrontModelsOnly = !mask.alpha && cullFrontMode >= 2;
	cullFrontKeepInline = cullFrontMode == 2;
	extern idCVar r_shadowMapCullFrontPull;
	cullFrontModelScale = idMath::ClampFloat( 0.5f, 1.0f, 1.0f - 5.0f * r_shadowMapCullFrontPull.GetFloat() / float( idMath::Imax( vLight->shadowMapPage.width, 1 ) ) );
	currentDepthScale = 1.0f;

	currentLightOrigin = idVec4( vLight->globalLightOrigin.x, vLight->globalLightOrigin.y, vLight->globalLightOrigin.z, 0.0f );
	currentMaxLightDistance = vLight->maxLightDistance;
	plainLightUniformsDirty = true;

	const renderCrop_t &page = mask.alpha ? vLight->alphaShadowPage : vLight->shadowMapPage;
	qglViewport( page.x, page.y, 6*page.width, page.width );
	// note: scissor must be always applied for correctness, also it is not view-dependent
	qglScissor( page.x, page.y, 6*page.width, page.width );
	SwitchProgram( plainProgram );

	if ( mask.clear )
		qglClear( GL_DEPTH_BUFFER_BIT );

	if ( mask.global )
		DrawLightInteractions( mask.alpha ? vLight->alphaShadows : vLight->globalShadows );

	if ( mask.local )
		DrawLightInteractions( mask.alpha ? vLight->alphaLocalShadows : vLight->localShadows );
}

void ShadowMapStage::End() {
	for ( int i = 0; i < 5; i++ ) {
		qglDisable( GL_CLIP_DISTANCE0 + i );
	}

	qglDisable( GL_POLYGON_OFFSET_FILL );
	GL_Cull( CT_FRONT_SIDED );

	frameBuffers->LeaveShadowMap();
}

bool ShadowMapStage::DrawShadowMapSingleLight( const viewDef_t *viewDef, const viewLight_t *vLight, const DrawMask &mask ) {
	if ( !ShouldDrawLight( vLight, mask ) )
		return false;

	TRACE_GL_SCOPE( "DrawShadowMapSingleLight" );

	Start( viewDef );
	DrawLight( vLight, mask );
	End();

	return true;
}

void ShadowMapStage::DrawShadowMapAllLights( const viewDef_t *viewDef, const DrawMask &mask ) {
	TRACE_GL_SCOPE( "DrawShadowMapAllLights" );

	Start( viewDef );
	for ( viewLight_t *vLight = viewDef->viewLights; vLight; vLight = vLight->next ) {
		if ( !ShouldDrawLight( vLight, mask ) )
			continue;
		DrawLight( vLight, mask );
	}
	End();
}

bool ShadowMapStage::ShouldDrawSurf( const drawSurf_t *surf ) const {
    const idMaterial *shader = surf->material;

    // some deforms may disable themselves by setting numIndexes = 0
    if ( !surf->numIndexes ) {
        return false;
    }

    if ( !surf->ambientCache.IsValid() || !surf->indexCache.IsValid() ) {
        #ifdef _DEBUG
        common->Printf( "ShadowMapStage: missing vertex or index cache\n" );
        #endif
        return false;
    }

	// #6571. parallax surfaces with this flag don't work well if the surface is rendered to shadow maps
	if ( auto parallaxStage = surf->material->GetParallaxStage() ) {
		if ( parallaxStage->parallax->offsetExternalShadows )
			return false;
	}

	return true;
}

void ShadowMapStage::DrawLightInteractions( const drawSurf_t *surfs ) {
	for ( const drawSurf_t *surf = surfs; surf; surf = surf->nextOnLight ) {
		if ( !ShouldDrawSurf( surf ) ) {
			continue;
		}
		if ( cullFrontModelsOnly ) {
			// worldspawn (and in mode 2 also inline brush/patch entities, which may be open patches) keeps both faces
			const int worldMask = cullFrontKeepInline ? ( DSF_WORLD_GEOMETRY | DSF_INLINE_MAP_MODEL ) : DSF_WORLD_GEOMETRY;
			const bool isWorld = ( surf->dsFlags & worldMask ) != 0;
			GL_Cull( isWorld ? CT_TWO_SIDED : CT_BACK_SIDED );
			currentDepthScale = isWorld ? 1.0f : cullFrontModelScale;
		}
		DrawSurf( surf );
	}
}

void ShadowMapStage::DrawSurf( const drawSurf_t *surf ) {
	SwitchProgram( plainProgram );

	const idMaterial *shader = surf->material;

	vertexCache.VertexPosition( surf->ambientCache );

	bool drawSolid = false;

	if ( shader->Coverage() == MC_OPAQUE || shader->Coverage() == MC_TRANSLUCENT ) {
		drawSolid = true;
	}

	// we may have multiple alpha tested stages
	if ( shader->Coverage() == MC_PERFORATED ) {

		if ( r_shadowMapAlphaTested.GetBool() ) {
			// if the only alpha tested stages are condition register omitted,
			// draw a normal opaque surface
			bool	didDraw = false;

			GL_CheckErrors();

			// perforated surfaces may have multiple alpha tested stages
			for ( int stage = 0; stage < shader->GetNumStages(); stage++ ) {
				const shaderStage_t *pStage = shader->GetStage( stage );

				if ( !pStage->hasAlphaTest ) {
					continue;
				}

				// check the stage enable condition
				if ( !surf->IsStageEnabled( pStage ) ) {
					continue;
				}

				// if we at least tried to draw an alpha tested stage,
				// we won't draw the opaque surface
				didDraw = true;

				// skip the entire stage if alpha would be black
				if ( surf->GetStageColor( pStage )[3] <= 0 ) {
					continue;
				}
				IssueDrawCommand( surf, pStage );
			}

			if ( !didDraw ) {
				drawSolid = true;
			}
		}
		else {
			drawSolid = true;
		}
	}

	if ( drawSolid ) {  // draw the entire surface solid
		IssueDrawCommand( surf, nullptr );
	}
}

void ShadowMapStage::IssueDrawCommand( const drawSurf_t *surf, const shaderStage_t *stage ) {
	if( stage ) {
		GL_SelectTexture( 0 );
		stage->texture.image->Bind();
	}

	uniforms->modelMatrix.Set( surf->space->modelMatrix );
	uniforms->depthScale.Set( currentDepthScale );

	if( stage ) {
		// set the alpha modulate
		uniforms->alphaTest.Set( surf->shaderRegisters[stage->alphaTestRegister] );
		uniforms->textureMatrix.Set( surf->GetTextureMatrix( stage ) );
	}
	else {
		uniforms->alphaTest.Set( -1.0f );
	}

	RB_DrawElementsInstanced( surf, 6, DCK_SHADOW );
}
