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
#pragma hdrstop

#include <time.h>
#include "renderer/backend/RenderBackend.h"
#include "renderer/backend/GpuSkinning.h"
#include "renderer/backend/GpuParticles.h"

#include "renderer/backend/stages/AmbientOcclusionStage.h"
#include "renderer/backend/GLSLProgram.h"
#include "renderer/backend/FrameBufferManager.h"
#include "renderer/backend/FrameBuffer.h"
#include "renderer/frontend/Interaction.h"
#include "renderer/resources/Image.h"

RenderBackend renderBackendImpl;
RenderBackend *renderBackend = &renderBackendImpl;

namespace {
	void CreateLightgemFbo( FrameBuffer *fbo ) {
		fbo->Init( DARKMOD_LG_RENDER_WIDTH, DARKMOD_LG_RENDER_WIDTH );
		fbo->AddColorRenderBuffer( 0, GL_RGB8 );
		fbo->AddDepthStencilRenderBuffer( GL_DEPTH24_STENCIL8 );
	}
}

RenderBackend::RenderBackend() {}

void RenderBackend::Init() {
	initialized = true;

	gpuSkinning.Init();
	gpuParticles.Init();
	depthStage.Init();
	interactionStage.Init();
	stencilShadowStage.Init();
	shadowMapStage.Init();
	surfacePassesStage.Init();
	lightPassesStage.Init();
	frobOutlineStage.Init();
	tonemapStage.Init();

	lightgemFbo = frameBuffers->CreateFromGenerator( "lightgem", CreateLightgemFbo );
	qglGenBuffers( 3, lightgemPbos );
	for ( int i = 0; i < 3; ++i ) {
		qglBindBuffer( GL_PIXEL_PACK_BUFFER, lightgemPbos[i] );
		qglBufferData( GL_PIXEL_PACK_BUFFER, DARKMOD_LG_RENDER_WIDTH * DARKMOD_LG_RENDER_WIDTH * DARKMOD_LG_BPP, nullptr, GL_STREAM_READ );
	}
	qglBindBuffer( GL_PIXEL_PACK_BUFFER, 0 ); // reset to default to allow sysmem ReadPixels if LG disabled
}

void RenderBackend::Shutdown() {
	if (!initialized)
		return;
	qglDeleteBuffers( 3, lightgemPbos );
	gpuSkinning.Shutdown();
	gpuParticles.Shutdown();
	
	tonemapStage.Shutdown();
	frobOutlineStage.Shutdown();
	lightPassesStage.Shutdown();
	surfacePassesStage.Shutdown();
	shadowMapStage.Shutdown();
	stencilShadowStage.Shutdown();
	interactionStage.Shutdown();
	depthStage.Shutdown();
}

void RenderBackend::DrawView( const viewDef_t *viewDef, bool colorIsBackground ) {
	TRACE_CPU_SCOPE_FORMAT( "DrawView", "viewCount = %d\nID = %d", viewDef->viewCount, viewDef->renderView.viewID );
	TRACE_GL_SCOPE( "DrawView" );

	// GPU skinning of all animated models of the frame (does nothing if already done)
	gpuSkinning.Execute();
	gpuParticles.Execute();

	// skip render bypasses everything that has models, assuming
	// them to be 3D views, but leaves 2D rendering visible
	if ( viewDef->viewEntitys && r_skipRender.GetBool() ) {
		return;
	}

	// skip render context sets the wgl context to NULL,
	// which should factor out the API cost, under the assumption
	// that all gl calls just return if the context isn't valid
	if ( viewDef->viewEntitys && r_skipRenderContext.GetBool() ) {
		GLimp_DeactivateContext();
	}
	backEnd.pc.c_surfaces += viewDef->numDrawSurfs;

	RB_ShowOverdraw();


	backEnd.depthFunc = GLS_DEPTHFUNC_EQUAL;

	// clear the framebuffer, set the projection matrix, etc
	RB_BeginDrawingView( colorIsBackground );

	backEnd.lightScale = r_lightScale.GetFloat();
	backEnd.overBright = 1.0f;

	drawSurf_t **drawSurfs = ( drawSurf_t ** )&viewDef->drawSurfs[ 0 ];
	int numDrawSurfs = viewDef->numDrawSurfs;

	// if we are just doing 2D rendering, no need to fill the depth buffer
	if ( viewDef->viewEntitys ) {
		// fill the depth buffer and clear color buffer to black except on subviews
		depthStage.DrawDepth( viewDef, drawSurfs, numDrawSurfs );
		if( ambientOcclusion->ShouldEnableForCurrentView() ) {
			ambientOcclusion->ComputeSSAOFromDepth();
		}
		DrawShadowsAndInteractions( viewDef );
	}

	int beforePostproc = 0;
	while ( beforePostproc < numDrawSurfs && drawSurfs[beforePostproc]->sort < SS_POST_PROCESS )
		beforePostproc++;
	const drawSurf_t **postprocSurfs = (const drawSurf_t **)drawSurfs + beforePostproc;
	int postprocCount = numDrawSurfs - beforePostproc;

	surfacePassesStage.DrawSurfaces( viewDef, (const drawSurf_t **)drawSurfs, beforePostproc );

	if (r_frobOutlineMode.IsModified())
	{
		r_frobOutlineMode.ClearModified();
		SetFrobOutlineMode(r_frobOutlineMode.GetInteger());
	}

	if ( (r_frobOutline.GetInteger() > 0 || r_newFrob.GetInteger() == 1) && !viewDef->IsLightGem() ) {
		frobOutlineStage.DrawFrobOutline( drawSurfs, numDrawSurfs , viewDef->renderView.isHighlightedEntityValuable );
	}

	LightPassesStage::DrawMask mask;
	mask.opaque = true;
	mask.translucent = false;
	lightPassesStage.DrawAllFogLights( viewDef, mask );

	lightPassesStage.DrawAllBlendLights( viewDef );
	volumetric->RenderAll( viewDef );

	if ( surfacePassesStage.NeedCurrentRenderTexture( viewDef, postprocSurfs, postprocCount ) )
		frameBuffers->UpdateCurrentRenderCopy();

	surfacePassesStage.DrawSurfaces( viewDef, postprocSurfs, postprocCount );

	// 2.08: second fog pass, translucent only
	mask.opaque = false;
	mask.translucent = true;
	lightPassesStage.DrawAllFogLights( viewDef, mask );

	RB_RenderDebugTools( drawSurfs, numDrawSurfs );

	// restore the context for 2D drawing if we were stubbing it out
	if ( r_skipRenderContext.GetBool() && viewDef->viewEntitys ) {
		GLimp_ActivateContext();
		RB_SetDefaultGLState();
	}
}

void RenderBackend::DrawLightgem( const viewDef_t *viewDef, byte *lightgemData ) {
	TRACE_GL_SCOPE( "DrawLightgem" );

	FrameBuffer *currentFbo = frameBuffers->activeFbo;
	FrameBuffer *renderFbo = frameBuffers->currentRenderFbo;
	frameBuffers->currentRenderFbo = lightgemFbo;
	lightgemFbo->Bind();
	
	DrawView( viewDef, false );

	{
		TRACE_GL_SCOPE( "CopyToPbo" );
		// asynchronously copy contents of the lightgem framebuffer to a pixel buffer
		qglBindBuffer( GL_PIXEL_PACK_BUFFER, lightgemPbos[currentLightgemPbo] );
		qglPixelStorei( GL_PACK_ALIGNMENT, 1 );	// otherwise small rows get padded to 32 bits
		qglReadPixels( 0, 0, DARKMOD_LG_RENDER_WIDTH, DARKMOD_LG_RENDER_WIDTH, GL_RGB, GL_UNSIGNED_BYTE, nullptr );
	}

	{
		TRACE_GL_SCOPE( "ReadFromPbo" );
		// advance PBO index and actually copy the data stored in that PBO to local memory
		// this PBO is from a previous frame, and data transfer should thus be reasonably fast
		currentLightgemPbo = ( currentLightgemPbo + 1 ) % 3;
		qglBindBuffer( GL_PIXEL_PACK_BUFFER, lightgemPbos[currentLightgemPbo] );
		qglGetBufferSubData( GL_PIXEL_PACK_BUFFER, 0, DARKMOD_LG_RENDER_WIDTH * DARKMOD_LG_RENDER_WIDTH * DARKMOD_LG_BPP, lightgemData );
	}

	qglBindBuffer( GL_PIXEL_PACK_BUFFER, 0 );
	currentFbo->Bind();
	frameBuffers->currentRenderFbo = renderFbo;
}

void RenderBackend::EndFrame() {}

idCVar r_shadowCapture(
	"r_shadowCapture", "0", CVAR_RENDERER | CVAR_INTEGER,
	"Diagnostic: set to 1 to capture the next frame into files in <savepath>/shadowcapture/ (then resets to 0): the shadow term of the nearest shadow-casting light "
	"alone (the current r_shadows mode), the depth buffer, the camera, the light, the cvars and the world-space triangles of its casters. "
	"The captured frame itself looks wrong (it shows only the shadow term). For better precision use r_fboColorBits 64."
);

namespace {

void CaptureWriteFile( const idStr &relPath, const void *data, int size ) {
	idFile *f = fileSystem->OpenFileWrite( relPath.c_str(), "fs_savepath", "" );
	if ( !f ) {
		common->Warning( "r_shadowCapture: cannot write %s", relPath.c_str() );
		return;
	}
	f->Write( data, size );
	fileSystem->CloseFile( f );
}

// portable float map: channels = 1 ("Pf") or 3 ("PF"), rows bottom to top (the same order as OpenGL readback)
void CaptureWritePfm( const idStr &relPath, int width, int height, int channels, const float *data ) {
	idStr header = va( "%s\n%d %d\n-1.0\n", channels == 1 ? "Pf" : "PF", width, height );
	const int headerSize = header.Length();
	const int dataSize = width * height * channels * (int)sizeof( float );
	byte *buffer = (byte*)Mem_Alloc( headerSize + dataSize );
	memcpy( buffer, header.c_str(), headerSize );
	memcpy( buffer + headerSize, data, dataSize );
	CaptureWriteFile( relPath, buffer, headerSize + dataSize );
	Mem_Free( buffer );
}

void CaptureAppendMatrix( idStr &out, const char *name, const float *m ) {
	out += va( "\t\"%s\": [", name );
	for ( int i = 0; i < 16; i++ )
		out += va( "%s%.9g", i ? ", " : "", m[i] );
	out += "],\n";
}

}

// writes everything needed to analyze the shadows of one light offline (see r_shadowCapture)
static void WriteShadowCapture( const viewDef_t *viewDef, const viewLight_t *vLight ) {
	// unique names (time and mode): never collides with files of earlier sessions
	static int captureIndex = 0;
	char timeText[64] = "";
	const time_t now = time( nullptr );
	if ( const struct tm *lt = localtime( &now ) )
		strftime( timeText, sizeof( timeText ), "%Y%m%d_%H%M%S", lt );
	const idStr prefix = va( "shadowcapture/%s_%d_mode%d_", timeText, captureIndex++, r_shadows.GetInteger() );

	// read the shadow term (color) and the depth of the render
	frameBuffers->UpdateCurrentRenderCopy();
	frameBuffers->UpdateCurrentDepthCopy();
	const int width = frameBuffers->currentRenderFbo->Width();
	const int height = frameBuffers->currentRenderFbo->Height();
	const int numPixels = width * height;
	float *rgba = (float*)Mem_Alloc( numPixels * 4 * sizeof( float ) );
	float *depth = (float*)Mem_Alloc( numPixels * sizeof( float ) );
	float *rgb = (float*)Mem_Alloc( numPixels * 3 * sizeof( float ) );

	GL_SelectTexture( 0 );
	globalImages->currentRenderImage->Bind();
	qglGetTexImage( GL_TEXTURE_2D, 0, GL_RGBA, GL_FLOAT, rgba );
	globalImages->currentDepthImage->Bind();
	qglGetTexImage( GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT, GL_FLOAT, depth );
	for ( int i = 0; i < numPixels; i++ ) {
		rgb[3 * i + 0] = rgba[4 * i + 0];	// shadow term of the light: 1 = lit, 0 = shadowed
		rgb[3 * i + 1] = rgba[4 * i + 1];	// 1 = this light drew the pixel
		rgb[3 * i + 2] = rgba[4 * i + 2];	// stencil: gap found by the depth search (-1 = none), else 0
	}
	CaptureWritePfm( prefix + "shadow.pfm", width, height, 3, rgb );
	CaptureWritePfm( prefix + "depth.pfm", width, height, 1, depth );
	Mem_Free( rgba );
	Mem_Free( depth );
	Mem_Free( rgb );

	// casters: world-space triangles of all surfaces which interact with the light and cast shadows
	idStr obj = "# r_shadowCapture: world-space triangles of shadow casters of the light (one object per surface)\n";
	int numTris = 0, numSurfaces = 0, numSkipped = 0, vertBase = 1;
	const idRenderLightLocal *lightDef = vLight->lightDef;
	for ( const idInteraction *inter = lightDef ? lightDef->firstInteraction : nullptr; inter; inter = inter->lightNext ) {
		if ( inter->IsDeferred() || !inter->entityDef )
			continue;
		const float *modelMatrix = inter->entityDef->modelMatrix;
		for ( int s = 0; s < inter->numSurfaces; s++ ) {
			const surfaceInteraction_t &sint = inter->surfaces[s];
			if ( !sint.ambientTris || !( sint.shadowVolumeTris || sint.shadowMapTris ) )
				continue;
			const srfTriangles_t *tri = sint.ambientTris;
			if ( !tri->verts || !tri->indexes || tri->numVerts <= 0 || tri->numIndexes < 3 ) {
				numSkipped++;
				continue;
			}
			numSurfaces++;
			obj += va( "o ent%d_surf%d\n", inter->entityDef->index, s );
			for ( int v = 0; v < tri->numVerts; v++ ) {
				idVec3 w;
				R_LocalPointToGlobal( modelMatrix, tri->verts[v].xyz, w );
				obj += va( "v %.5f %.5f %.5f\n", w.x, w.y, w.z );
			}
			for ( int i = 0; i + 2 < tri->numIndexes; i += 3 ) {
				obj += va( "f %d %d %d\n", vertBase + (int)tri->indexes[i], vertBase + (int)tri->indexes[i + 1], vertBase + (int)tri->indexes[i + 2] );
				numTris++;
			}
			vertBase += tri->numVerts;
		}
	}
	CaptureWriteFile( prefix + "casters.obj", obj.c_str(), obj.Length() );

	// camera, light, cvars
	idStr json = "{\n";
	json += va( "\t\"width\": %d,\n\t\"height\": %d,\n", width, height );
	json += va( "\t\"depth_format\": \"window-space depth 0..1, convert with projectionMatrix\",\n" );
	json += va( "\t\"shadow_format\": \"PFM RGB: R = shadow term of this light only (1 lit, 0 shadowed), G = pixel drawn by this light, rows bottom to top\",\n" );
	json += va( "\t\"r_shadows\": %d,\n\t\"light_shadows_mode\": %d,\n\t\"wedge_mode\": %d,\n", r_shadows.GetInteger(), (int)vLight->shadows, R_SoftShadowsWedgeMode() );
	const idVec3 &eye = viewDef->renderView.vieworg;
	const idMat3 &axis = viewDef->renderView.viewaxis;
	json += va( "\t\"view_origin\": [%.6f, %.6f, %.6f],\n", eye.x, eye.y, eye.z );
	json += va( "\t\"view_axis_rows\": [[%.9g, %.9g, %.9g], [%.9g, %.9g, %.9g], [%.9g, %.9g, %.9g]],\n",
		axis[0][0], axis[0][1], axis[0][2], axis[1][0], axis[1][1], axis[1][2], axis[2][0], axis[2][1], axis[2][2] );
	json += va( "\t\"fov_x\": %.6f,\n\t\"fov_y\": %.6f,\n", viewDef->renderView.fov_x, viewDef->renderView.fov_y );
	CaptureAppendMatrix( json, "projection_matrix_gl_column_major", viewDef->projectionMatrix );
	CaptureAppendMatrix( json, "world_to_view_matrix_gl_column_major", viewDef->worldSpace.modelViewMatrix );
	json += va( "\t\"light_origin\": [%.6f, %.6f, %.6f],\n", vLight->globalLightOrigin.x, vLight->globalLightOrigin.y, vLight->globalLightOrigin.z );
	json += va( "\t\"light_is_point\": %d,\n\t\"light_max_distance\": %.6f,\n", vLight->pointLight ? 1 : 0, vLight->maxLightDistance );
	json += "\t\"light_project_planes\": [";
	for ( int i = 0; i < 4; i++ )
		json += va( "%s[%.9g, %.9g, %.9g, %.9g]", i ? ", " : "", vLight->lightProject[i][0], vLight->lightProject[i][1], vLight->lightProject[i][2], vLight->lightProject[i][3] );
	json += "],\n";
	json += va( "\t\"caster_surfaces\": %d,\n\t\"caster_triangles\": %d,\n\t\"caster_surfaces_without_cpu_geometry\": %d,\n", numSurfaces, numTris, numSkipped );
	json += "\t\"note\": \"casters are in the model pose (GPU skinned models are not deformed); ambient_tris of surfaces with shadow volumes or shadow map triangles\",\n";
	static const char *cvarNames[] = {
		"r_shadows", "r_softShadowsQuality", "r_softShadowsRadius", "r_softShadowsLightRadiusScale", "r_stencilSoftWidthScale", "r_shadowMapScreenSoftWidthScale",
		"r_softShadowsPenumbraCap", "r_softShadowsViewHalfDist", "r_softShadowsScreenMinBlurPx", "r_softShadowsScreenBlurQuad", "r_softShadowsOverlapDarken", "r_softShadowsBlockerSteps", "r_softShadowsBlockerCone", "r_softShadowsBlockerBias", "r_softShadowsBlockerRelax", "r_softShadowsBlockerMerge", "r_softShadowsSilhouette", "r_softShadowsSilhouetteBand", "r_softShadowsSilhouetteReach", "r_softShadowsSilhouetteFlood", "r_softShadowsSilhouetteSmooth", "r_softShadowsSilhouetteCloseDist", "r_softShadowsSilhouetteCloseDiff", "r_softShadowsSilhouetteClosePx", "r_softShadowsSilhouetteJitter", "r_softShadowsSilhouetteJitterTail", "r_softShadowsSilhouetteJitterNear", "r_softShadowsSilhouetteSelfBias", "r_softShadowsSilhouetteDiv", "r_softShadowsScreenFallback", "r_softShadowsScreenFarBlend", "r_stencilSoftMaxBlur", "r_softShadowsWedgeMinBlur",
		"r_softShadowsWedgeMinAngle", "r_softShadowsWedgeFallback", "r_softShadowsWedgeFallbackInner", "r_softShadowsWedgeLodDist", "r_softShadowsWedgeSelfBias",
		"r_shadowMapScreenSoft", "r_shadowMapScreenSoftTaps", "r_shadowMapScreenSoftSearch", "r_shadowMapSize", "r_shadowMapMinBlurTexels", "r_softShadowsFilter", "r_softShadowsDisk",
		"r_fboColorBits", "r_multiSamples", "r_fboResolution"
	};
	json += "\t\"cvars\": {\n";
	const int numCvars = sizeof( cvarNames ) / sizeof( cvarNames[0] );
	for ( int i = 0; i < numCvars; i++ )
		json += va( "\t\t\"%s\": \"%s\"%s\n", cvarNames[i], cvarSystem->GetCVarString( cvarNames[i] ), i + 1 < numCvars ? "," : "" );
	json += "\t}\n}\n";
	CaptureWriteFile( prefix + "info.json", json.c_str(), json.Length() );

	common->Printf( "r_shadowCapture: wrote %s* (%dx%d, %d caster surfaces, %d triangles) to the save path\n", prefix.c_str(), width, height, numSurfaces, numTris );
}


void RenderBackend::DrawInteractionsWithShadowMapping( const viewDef_t *viewDef, const viewLight_t *vLight ) {
	TRACE_GL_SCOPE( "DrawLight_ShadowMap" );

	if ( vLight->globalShadows || vLight->localShadows ) {
		ShadowMapStage::DrawMask mask;

		mask.clear = true;
		mask.global = true;
		mask.local = false;
		shadowMapStage.DrawShadowMapSingleLight( viewDef, vLight, mask );

		interactionStage.DrawInteractions( viewDef, vLight, DSL_LOCAL, nullptr );

		mask.clear = false;
		mask.global = false;
		mask.local = true;
		shadowMapStage.DrawShadowMapSingleLight( viewDef, vLight, mask );

	} else {
		interactionStage.DrawInteractions( viewDef, vLight, DSL_LOCAL, nullptr );
	}

	interactionStage.DrawInteractions( viewDef, vLight, DSL_GLOBAL, nullptr );

	interactionStage.DrawInteractions( viewDef, vLight, DSL_TRANSLUCENT, nullptr );

	GLSLProgram::Deactivate();
}

void RenderBackend::DrawInteractionsWithStencilShadows( const viewDef_t *viewDef, const viewLight_t *vLight ) {
	TRACE_GL_SCOPE( "DrawLight_Stencil" );

	bool useShadowFbo = r_softShadowsQuality.GetBool() && !viewDef->IsLightGem();
	idScreenRect lightScissor = stencilShadowStage.ExpandScissorRectForSoftShadows( viewDef, vLight->scissorRect );

	// alpha-tested casters (foliage, grates) have no shadow volumes: they are rendered into a small shadow map page,
	// which is later multiplied into the light by the interaction shader (not used for volumetric lights: they force shadow maps)
	// like for shadow maps: global casters first, noselfshadow casters are added after the local interactions
	if ( vLight->alphaShadowPage.width > 0 ) {
		ShadowMapStage::DrawMask alphaMask;
		alphaMask.clear = true;
		alphaMask.global = true;
		alphaMask.local = false;
		alphaMask.alpha = true;
		shadowMapStage.DrawShadowMapSingleLight( viewDef, vLight, alphaMask );
	}

	const bool useWedge = useShadowFbo && R_SoftShadowsWedgeMode() > 0;
	// soft shadows: find blockers once per pixel (or clear wedge delta buffer), interactions use the result
	interactionStage.penumbraImage = nullptr;
	stencilShadowStage.ResetPenumbraBuffer();
	stencilShadowStage.ResetSilhouetteBuffer();
	stencilShadowStage.ResetWedgeBuffer();
	if ( useWedge && ( vLight->globalShadows || vLight->localShadows ) ) {
		stencilShadowStage.ClearWedgeBuffer( viewDef, lightScissor );
		interactionStage.penumbraImage = stencilShadowStage.GetWedgeImage();
	} else if ( useShadowFbo && ( vLight->globalShadows || vLight->localShadows ) ) {
		stencilShadowStage.FillSilhouetteDistances( viewDef, vLight, lightScissor );
		stencilShadowStage.FillPenumbraBuffer( viewDef, vLight, lightScissor );
		interactionStage.penumbraImage = stencilShadowStage.GetPenumbraImage();
	}

	// clear the stencil buffer if needed
	if ( vLight->globalShadows || vLight->localShadows ) {
		backEnd.currentScissor = lightScissor;
		FB_ApplyScissor();

		if ( useShadowFbo ) {
			frameBuffers->EnterShadowStencil();
		}
		qglClear( GL_STENCIL_BUFFER_BIT );
	} else {
		// no shadows, so no need to read or write the stencil buffer
		qglStencilFunc( GL_ALWAYS, 128, 255 );
	}

	if ( vLight->globalShadows ) {
		stencilShadowStage.DrawStencilShadows( viewDef, vLight, vLight->globalShadows );
		if ( useShadowFbo && r_multiSamples.GetInteger() > 1 ) {
			backEnd.currentScissor = lightScissor;
			FB_ApplyScissor();
			frameBuffers->ResolveShadowStencilAA();
		}
	}

	if ( useShadowFbo ) {
		frameBuffers->LeaveShadowStencil();
	}
	if ( useWedge && vLight->globalShadows ) {
		stencilShadowStage.DrawWedgeShadows( viewDef, vLight, vLight->globalShadows );
	}
	interactionStage.DrawInteractions( viewDef, vLight, DSL_LOCAL, nullptr );

	if ( vLight->alphaShadowPage.width > 0 && vLight->alphaLocalShadows ) {
		ShadowMapStage::DrawMask alphaMask;
		alphaMask.clear = false;
		alphaMask.global = false;
		alphaMask.local = true;
		alphaMask.alpha = true;
		shadowMapStage.DrawShadowMapSingleLight( viewDef, vLight, alphaMask );
	}

	if ( useShadowFbo ) {
		frameBuffers->EnterShadowStencil();
	}

	if ( vLight->localShadows ) {
		stencilShadowStage.DrawStencilShadows( viewDef, vLight, vLight->localShadows );
		if ( useShadowFbo && r_multiSamples.GetInteger() > 1 ) {
			backEnd.currentScissor = lightScissor;
			FB_ApplyScissor();
			frameBuffers->ResolveShadowStencilAA();
		}
	}
	if ( !useWedge && ( vLight->globalShadows || vLight->localShadows ) ) {
		stencilShadowStage.FillStencilShadowMipmaps( viewDef, lightScissor );
	}

	if ( useShadowFbo ) {
		frameBuffers->LeaveShadowStencil();
	}

	if ( useWedge && vLight->localShadows ) {
		stencilShadowStage.DrawWedgeShadows( viewDef, vLight, vLight->localShadows );
	}

	interactionStage.DrawInteractions( viewDef, vLight, DSL_GLOBAL, useWedge ? nullptr : &stencilShadowStage.stencilShadowMipmap );
	interactionStage.penumbraImage = nullptr;

	qglStencilFunc( GL_ALWAYS, 128, 255 );
	interactionStage.DrawInteractions( viewDef, vLight, DSL_TRANSLUCENT, nullptr );

	GLSLProgram::Deactivate();
}

void RenderBackend::DrawShadowsAndInteractions( const viewDef_t *viewDef ) {
	TRACE_GL_SCOPE( "LightInteractions" );

	// r_shadowCapture: only the nearest shadow-casting light is drawn, as its shadow term alone
	const viewLight_t *captureLight = nullptr;
	if ( r_shadowCapture.GetInteger() > 0 && !viewDef->IsLightGem() && !viewDef->isSubview ) {
		float bestDist = idMath::INFINITY;
		for ( const viewLight_t *vLight = viewDef->viewLights; vLight; vLight = vLight->next ) {
			if ( !interactionStage.ShouldDrawLight( vLight ) || !( vLight->globalShadows || vLight->localShadows ) )
				continue;
			float dist = ( vLight->globalLightOrigin - viewDef->renderView.vieworg ).LengthSqr();
			if ( dist < bestDist ) {
				bestDist = dist;
				captureLight = vLight;
			}
		}
		if ( captureLight ) {
			interactionStage.shadowCaptureMode = true;
			GL_ScissorRelative( 0, 0, 1, 1 );
			qglClearColor( 0, 0, 0, 0 );
			qglClear( GL_COLOR_BUFFER_BIT );
		}
	}

	bool singlePassShadowMaps = r_shadows.GetInteger() == 2 && r_shadowMapSinglePass.GetBool();
	if ( singlePassShadowMaps ) {
		for ( int pass = 0; pass < 2; pass++ ) {
			// draw all shadow maps: global on pass 0, add local on pass 1
			ShadowMapStage::DrawMask mask;
			mask.clear = ( pass == 0 );
			mask.global = ( pass == 0 );
			mask.local = ( pass == 1 );
			shadowMapStage.DrawShadowMapAllLights( viewDef, mask );

			// draw interactions for all shadow-mapped lights
			for ( viewLight_t *vLight = viewDef->viewLights; vLight; vLight = vLight->next ) {
				if ( !interactionStage.ShouldDrawLight( vLight ) || vLight->shadows != LS_MAPS )
					continue;
				if ( captureLight && vLight != captureLight )
					continue;

				if ( pass == 0 ) {
					interactionStage.DrawInteractions( viewDef, vLight, DSL_LOCAL, nullptr );
				} else {
					interactionStage.DrawInteractions( viewDef, vLight, DSL_GLOBAL, nullptr );
					interactionStage.DrawInteractions( viewDef, vLight, DSL_TRANSLUCENT, nullptr );
				}
			}
		}
	}

	// draw interactions and shadows for each light separately
	// note: even with single-pass shadow maps on, we might still have some stencil-shadowed lights to process here
	for ( viewLight_t *vLight = viewDef->viewLights; vLight; vLight = vLight->next ) {
		if ( !interactionStage.ShouldDrawLight( vLight ) )
			continue;
		if ( captureLight && vLight != captureLight )
			continue;
	
		if ( vLight->shadows == LS_MAPS ) {
			if ( !singlePassShadowMaps ) {
				DrawInteractionsWithShadowMapping( viewDef, vLight );
			}
		} else {
			DrawInteractionsWithStencilShadows( viewDef, vLight );
		}
	}

	// disable stencil shadow test
	qglStencilFunc( GL_ALWAYS, 128, 255 );
	GL_SelectTexture( 0 );

	if ( captureLight ) {
		interactionStage.shadowCaptureMode = false;
		WriteShadowCapture( viewDef, captureLight );
		r_shadowCapture.SetInteger( 0 );
	}
}

void RenderBackend::Tonemap() {
	tonemapStage.ApplyTonemap( frameBuffers->defaultFbo, globalImages->guiRenderImage );
}
