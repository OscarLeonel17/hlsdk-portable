//========= Copyright (c) 1996-2002, Valve LLC, All rights reserved. ============
//
// Purpose: 
//
// $NoKeywords: $
//=============================================================================

// Client side entity management functions

#include <memory.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "hud.h"
#include "cl_util.h"
#include "const.h"
#include "entity_types.h"
#include "studio_event.h" // def. of mstudioevent_t
#include "r_efx.h"
#include "event_api.h"
#include "pm_defs.h"
#include "pmtrace.h"	
#include "pm_shared.h"
#include "com_model.h"
#include "studio.h"
#include "r_studioint.h"
extern engine_studio_api_t IEngineStudio;

void Game_AddObjects( void );
extern "C" int CL_IsThirdPerson( void );
extern vec3_t v_origin;
extern vec3_t v_angles;

int g_iAlive = 1;

#ifndef kRenderFxHloeShadowOnly
#define kRenderFxHloeShadowOnly 25
#endif

static cl_entity_t g_PlayerFP;
static cl_entity_t g_PlayerShadow;
static cl_entity_t g_KickViewEnt;
static cvar_t *cl_fp_shadow = NULL;
static cvar_t *cl_fp_shadow_z = NULL;
static vec3_t s_vecPredictedOrigin( 0.0f, 0.0f, 0.0f );
static float s_flPredictedTime = -1.0f;

static cvar_t *cl_firstperson_body = NULL;
static cvar_t *cl_firstperson_body_offset = NULL;
static cvar_t *cl_firstperson_body_crouch_offset = NULL;
static cvar_t *cl_firstperson_body_back_offset = NULL;
static cvar_t *cl_firstperson_body_z = NULL;
static cvar_t *cl_firstperson_body_turn = NULL;
static cvar_t *cl_firstperson_body_swim_offset = NULL;
static cvar_t *cl_firstperson_body_swim_z = NULL;
static cvar_t *cl_firstperson_body_slide_offset = NULL;
static cvar_t *cl_firstperson_body_slide_z = NULL;

static bool IsFirstPersonShadowActive( void )
{
	if( !g_iAlive || g_iUser1 || CL_IsThirdPerson() )
		return false;

	if( !cl_fp_shadow )
		cl_fp_shadow = gEngfuncs.pfnRegisterVariable( "cl_fp_shadow", "1", FCVAR_ARCHIVE );
	if( cl_fp_shadow && cl_fp_shadow->value <= 0.0f )
		return false;

	cvar_t *pShadows = gEngfuncs.pfnGetCvarPointer( "r_shadows" );
	if( !pShadows || pShadows->value <= 0.0f )
		return false;

	cvar_t *pPotato = gEngfuncs.pfnGetCvarPointer( "r_potato" );
	if( pPotato && pPotato->value > 0.0f )
		return false;

	return true;
}

static bool  s_bLegsSlideActive = false;
static float s_flLegsSlideStart = -10.0f;
static float s_flLegsSlideDur = 0.90f;

void Legs_TriggerSlide( float flDuration )
{
	if( flDuration <= 0.05f )
	{
		s_bLegsSlideActive = false;
		return;
	}
	s_bLegsSlideActive = true;
	s_flLegsSlideStart = gEngfuncs.GetClientTime();
	s_flLegsSlideDur = flDuration;
}

static int   s_iLegsKickMode = 0;       // 0 = nada, 1 = kick (miss, seq 0), 2 = kickhit (hit, seq 1)
static float s_flLegsKickStart = -10.0f;
static float s_flLegsKickDur = 0.37f;

void Legs_TriggerKick( int iMode )
{
	if( iMode <= 0 )
	{
		s_iLegsKickMode = 0;
		return;
	}
	s_iLegsKickMode = ( iMode == 2 ) ? 2 : 1;
	s_flLegsKickStart = gEngfuncs.GetClientTime();
	s_flLegsKickDur = -1.0f;
}

static void Legs_UpdateKickTimer( float flNow )
{
	if( s_iLegsKickMode <= 0 )
		return;

	if( flNow < s_flLegsKickStart )
		s_flLegsKickStart = flNow;

	float flDur = s_flLegsKickDur;
	if( flDur <= 0.0f )
		flDur = ( s_iLegsKickMode == 2 ) ? ( 15.0f / 30.0f + 0.03f ) : ( 10.0f / 30.0f + 0.03f );

	if( ( flNow - s_flLegsKickStart ) >= flDur )
		s_iLegsKickMode = 0;
}

static bool ContainsInsensitive( const char *haystack, const char *needle )
{
	if( !haystack || !needle || !needle[0] )
		return false;

	for( const char *h = haystack; *h; h++ )
	{
		const char *p1 = h;
		const char *p2 = needle;
		while( *p1 && *p2 )
		{
			char c1 = ( *p1 >= 'A' && *p1 <= 'Z' ) ? ( *p1 + 32 ) : *p1;
			char c2 = ( *p2 >= 'A' && *p2 <= 'Z' ) ? ( *p2 + 32 ) : *p2;
			if( c1 != c2 )
				break;
			p1++;
			p2++;
		}
		if( !*p2 )
			return true;
	}
	return false;
}

static int FindSequenceByName( struct model_s *mod, const char *name )
{
	if( !mod || !name || mod->type != mod_studio )
		return -1;

	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( mod );
	if( !pstudiohdr )
		return -1;

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex );
	for( int i = 0; i < pstudiohdr->numseq; i++ )
	{
		if( !stricmp( pseqdesc[i].label, name ) )
			return i;
	}

	return -1;
}

static void SetBodyGroupByName( studiohdr_t *phdr, int &iBody, const char *pszPartName, int iSubModel )
{
	if( !phdr || !pszPartName || phdr->numbodyparts <= 0 )
		return;

	mstudiobodyparts_t *pbody = (mstudiobodyparts_t *)( (byte *)phdr + phdr->bodypartindex );
	for( int i = 0; i < phdr->numbodyparts; i++ )
	{
		if( !stricmp( pbody[i].name, pszPartName ) )
		{
			if( pbody[i].nummodels <= 1 || pbody[i].base <= 0 )
				return;
			int iCurrent = ( iBody / pbody[i].base ) % pbody[i].nummodels;
			if( iSubModel < 0 ) iSubModel = 0;
			if( iSubModel >= pbody[i].nummodels ) iSubModel = pbody[i].nummodels - 1;
			iBody = ( iBody - ( iCurrent * pbody[i].base ) ) + ( iSubModel * pbody[i].base );
			return;
		}
	}
}

static int FindSequenceBySub( struct model_s *mod, const char *sub )
{
	if( !mod || !sub || mod->type != mod_studio )
		return -1;

	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( mod );
	if( !pstudiohdr )
		return -1;

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex );
	for( int i = 0; i < pstudiohdr->numseq; i++ )
	{
		if( ContainsInsensitive( pseqdesc[i].label, sub ) )
			return i;
	}

	return -1;
}

static int FindOtherCrouchSeq( struct model_s *mod, int excludeSeq )
{
	if( !mod || mod->type != mod_studio )
		return -1;

	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( mod );
	if( !pstudiohdr )
		return -1;

	mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex );
	for( int i = 0; i < pstudiohdr->numseq; i++ )
	{
		if( i == excludeSeq )
			continue;
		if( pseqdesc[i].numframes > 1 &&
			!ContainsInsensitive( pseqdesc[i].label, "aim" ) &&
			( ContainsInsensitive( pseqdesc[i].label, "crouch" ) || ContainsInsensitive( pseqdesc[i].label, "duck" ) ) )
			return i;
	}

	return -1;
}

static void UpdateClearFlashlight( struct cl_entity_s *ent )
{
	if( !ent || !ent->player )
		return;

	if( !( ent->curstate.effects & EF_DIMLIGHT ) )
		return;

	// Desactivamos EF_DIMLIGHT para que el motor no dibuje la linterna opaca original
	ent->curstate.effects &= ~EF_DIMLIGHT;

	cl_entity_t *localPlayer = gEngfuncs.GetLocalPlayer();
	if( ent == localPlayer )
	{
		vec3_t vecAngles, vecForward, vecViewOfs, vecSrc, vecEnd;
		pmtrace_t tr;

		gEngfuncs.GetViewAngles( vecAngles );
		gEngfuncs.pfnAngleVectors( vecAngles, vecForward, NULL, NULL );
		gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( vecViewOfs );

		VectorAdd( ent->origin, vecViewOfs, vecSrc );
		VectorMA( vecSrc, 12.0f, vecForward, vecSrc );
		VectorMA( vecSrc, 800.0f, vecForward, vecEnd );

		gEngfuncs.pEventAPI->EV_PushPMStates();
		gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );
		gEngfuncs.pEventAPI->EV_PlayerTrace( vecSrc, vecEnd, PM_STUDIO_IGNORE, -1, &tr );
		gEngfuncs.pEventAPI->EV_PopPMStates();

		float flTime = gEngfuncs.GetClientTime();

		// Luz 1: Ilumina de forma suave y clara delante tuyo
		dlight_t *dlNear = gEngfuncs.pEfxAPI->CL_AllocDlight( ent->index );
		VectorMA( vecSrc, 95.0f, vecForward, dlNear->origin );
		dlNear->radius = 150.0f;
		dlNear->color.r = 215;
		dlNear->color.g = 225;
		dlNear->color.b = 240;
		dlNear->die = flTime + 0.05f;

		// Luz 2: Luz principal clara en el punto donde apunta la mira (sin exagerar lejos)
		dlight_t *dlFar = gEngfuncs.pEfxAPI->CL_AllocDlight( ent->index + 64 );
		VectorMA( tr.endpos, -14.0f, vecForward, dlFar->origin );
		dlFar->radius = 215.0f;
		dlFar->color.r = 255;
		dlFar->color.g = 255;
		dlFar->color.b = 248;
		dlFar->die = flTime + 0.05f;
	}
	else
	{
		vec3_t vecForward, vecSrc, vecEnd;
		pmtrace_t tr;

		gEngfuncs.pfnAngleVectors( ent->angles, vecForward, NULL, NULL );
		VectorCopy( ent->origin, vecSrc );
		vecSrc[2] += 24.0f;
		VectorMA( vecSrc, 16.0f, vecForward, vecSrc );
		VectorMA( vecSrc, 800.0f, vecForward, vecEnd );

		gEngfuncs.pEventAPI->EV_PushPMStates();
		gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );
		gEngfuncs.pEventAPI->EV_PlayerTrace( vecSrc, vecEnd, PM_STUDIO_IGNORE, -1, &tr );
		gEngfuncs.pEventAPI->EV_PopPMStates();

		dlight_t *dl = gEngfuncs.pEfxAPI->CL_AllocDlight( ent->index );
		VectorMA( tr.endpos, -14.0f, vecForward, dl->origin );
		dl->radius = 200.0f;
		dl->color.r = 255;
		dl->color.g = 255;
		dl->color.b = 245;
		dl->die = gEngfuncs.GetClientTime() + 0.05f;
	}
}

// Normaliza un angulo a -180..180
static float AngDiff180( float a )
{
	while( a > 180.0f ) a -= 360.0f;
	while( a < -180.0f ) a += 360.0f;
	return a;
}

// Contenidos de agua (agua, slime, lava y corrientes)
static bool IsWaterContents( int c )
{
	return ( c == CONTENTS_WATER || c == CONTENTS_SLIME || c == CONTENTS_LAVA || ( c <= -9 && c >= -14 ) );
}

static void UpdateFirstPersonBody( void )
{
	if( !cl_firstperson_body )
		cl_firstperson_body = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body", "1", FCVAR_ARCHIVE );

	if( !cl_firstperson_body || cl_firstperson_body->value <= 0.0f )
		return;

	if( !g_iAlive || g_iUser1 || CL_IsThirdPerson() )
		return;

	cl_entity_t *player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return;

	if( !cl_firstperson_body_offset )
		cl_firstperson_body_offset = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_offset", "-18", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_crouch_offset )
		cl_firstperson_body_crouch_offset = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_crouch_offset", "-4", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_back_offset )
		cl_firstperson_body_back_offset = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_back_offset", "-4", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_z )
		cl_firstperson_body_z = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_z", "0", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_turn )
		cl_firstperson_body_turn = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_turn", "1", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_swim_offset )
		cl_firstperson_body_swim_offset = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_swim_offset", "-10", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_swim_z )
		cl_firstperson_body_swim_z = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_swim_z", "-8", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_slide_offset )
		cl_firstperson_body_slide_offset = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_slide_offset", "-12", FCVAR_ARCHIVE );

	if( !cl_firstperson_body_slide_z )
		cl_firstperson_body_slide_z = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body_slide_z", "-6", FCVAR_ARCHIVE );

	int modelindex = 0;
	struct model_s *mod = gEngfuncs.CL_LoadModel( "models/player_legs.mdl", &modelindex );
	if( !mod )
		mod = IEngineStudio.Mod_ForName( "models/player_legs.mdl", 0 );

	if( !mod )
	{
		static bool s_bFailReported = false;
		if( !s_bFailReported )
		{
			s_bFailReported = true;
			gEngfuncs.Con_Printf( "[legs] NO se pudo cargar models/player_legs.mdl (mod=%d index=%d)\n", mod ? 1 : 0, modelindex );
		}
		return;
	}

	float flNow = gEngfuncs.GetClientTime();
	vec3_t vecViewAngles, vecViewOfs, vecRawBaseOrigin, vecBaseOrigin;
	gEngfuncs.GetViewAngles( vecViewAngles );
	gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( vecViewOfs );

	// Usar la posicion predicha del frame actual (evita retraso lateral al strafear)
	if( s_flPredictedTime > 0.0f && ( flNow - s_flPredictedTime ) < 0.1f && Length( s_vecPredictedOrigin ) > 0.01f )
	{
		VectorCopy( s_vecPredictedOrigin, vecRawBaseOrigin );
	}
	else if( Length( player->origin ) > 0.01f )
	{
		VectorCopy( player->origin, vecRawBaseOrigin );
	}
	else if( Length( v_origin ) > 0.01f )
	{
		VectorSubtract( v_origin, vecViewOfs, vecRawBaseOrigin );
	}
	else
	{
		VectorCopy( player->origin, vecRawBaseOrigin );
	}

	bool bDucking = ( player->curstate.usehull == 1 ) || ( vecViewOfs[2] < 20.0f );

	// Calcular velocidad real del jugador aunque player->curstate.velocity venga en 0 en singleplayer
	static vec3_t s_vecPrevRawOrg( 0.0f, 0.0f, 0.0f );
	static float s_flPrevVelTime = 0.0f;
	static bool s_bHasPrevOrg = false;
	static float s_flSmoothSpeed2D = 0.0f;
	static float s_flSmoothFwdVel = 0.0f;

	float dt = flNow - s_flPrevVelTime;
	float deltaVelX = 0.0f;
	float deltaVelY = 0.0f;
	float deltaSpeed2D = 0.0f;

	if( s_bHasPrevOrg && dt > 0.0001f && dt < 0.25f )
	{
		deltaVelX = ( vecRawBaseOrigin[0] - s_vecPrevRawOrg[0] ) / dt;
		deltaVelY = ( vecRawBaseOrigin[1] - s_vecPrevRawOrg[1] ) / dt;
		deltaSpeed2D = sqrtf( deltaVelX * deltaVelX + deltaVelY * deltaVelY );
	}
	VectorCopy( vecRawBaseOrigin, s_vecPrevRawOrg );
	s_flPrevVelTime = flNow;
	s_bHasPrevOrg = true;

	vec3_t vecFlatAngles( 0.0f, vecViewAngles[1], 0.0f );
	vec3_t vecFlatForward;
	gEngfuncs.pfnAngleVectors( vecFlatAngles, vecFlatForward, NULL, NULL );

	float entVelX = player->curstate.velocity[0];
	float entVelY = player->curstate.velocity[1];
	float entSpeed2D = sqrtf( entVelX * entVelX + entVelY * entVelY );
	float rawSpeed2D = ( deltaSpeed2D > entSpeed2D ) ? deltaSpeed2D : entSpeed2D;
	float useVelX = ( deltaSpeed2D > entSpeed2D ) ? deltaVelX : entVelX;
	float useVelY = ( deltaSpeed2D > entSpeed2D ) ? deltaVelY : entVelY;
	float rawFwdVel = useVelX * vecFlatForward[0] + useVelY * vecFlatForward[1];

	s_flSmoothSpeed2D += ( rawSpeed2D - s_flSmoothSpeed2D ) * 0.45f;
	s_flSmoothFwdVel += ( rawFwdVel - s_flSmoothFwdVel ) * 0.35f;

	bool bMovingBack = ( s_flSmoothFwdVel < -30.0f );

	// Detectar si esta en el aire sin cortarse en el punto mas alto del salto (histeresis de suelo)
	static bool s_bInAir = false;
	{
		float traceDepth = s_bInAir ? 4.0f : 11.0f;
		vec3_t vecTraceEnd( vecRawBaseOrigin[0], vecRawBaseOrigin[1], vecRawBaseOrigin[2] - traceDepth );
		pmtrace_t groundTr;
		gEngfuncs.pEventAPI->EV_PushPMStates();
		gEngfuncs.pEventAPI->EV_SetTraceHull( bDucking ? 1 : 0 );
		gEngfuncs.pEventAPI->EV_PlayerTrace( vecRawBaseOrigin, vecTraceEnd, PM_STUDIO_IGNORE, -1, &groundTr );
		gEngfuncs.pEventAPI->EV_PopPMStates();
		s_bInAir = ( groundTr.fraction >= 1.0f );
	}

	// Nivel de agua: 0 fuera, 1 pies, 2 cintura, 3 ojos
	int iWaterLevel = 0;
	{
		float flHalf = bDucking ? 18.0f : 36.0f;
		float feetZ = vecRawBaseOrigin[2] - flHalf;
		vec3_t pFeet( vecRawBaseOrigin[0], vecRawBaseOrigin[1], feetZ + 1.0f );
		vec3_t pWaist( vecRawBaseOrigin[0], vecRawBaseOrigin[1], feetZ + flHalf );
		vec3_t pEyes( vecRawBaseOrigin[0], vecRawBaseOrigin[1], vecRawBaseOrigin[2] + vecViewOfs[2] );

		if( IsWaterContents( gEngfuncs.PM_PointContents( pFeet, NULL ) ) )
		{
			iWaterLevel = 1;
			if( IsWaterContents( gEngfuncs.PM_PointContents( pWaist, NULL ) ) )
			{
				iWaterLevel = 2;
				if( IsWaterContents( gEngfuncs.PM_PointContents( pEyes, NULL ) ) )
					iWaterLevel = 3;
			}
		}
	}

	VectorCopy( vecRawBaseOrigin, vecBaseOrigin );

	if( s_bLegsSlideActive )
	{
		if( flNow < s_flLegsSlideStart )
			s_flLegsSlideStart = flNow;
		if( ( flNow - s_flLegsSlideStart ) >= s_flLegsSlideDur || iWaterLevel >= 2 )
			s_bLegsSlideActive = false;
	}

	bool bIsSwimming = ( iWaterLevel >= 2 && s_bInAir );
	float totalForwardOffset = cl_firstperson_body_offset ? cl_firstperson_body_offset->value : -18.0f;
	if( s_bLegsSlideActive && cl_firstperson_body_slide_offset )
		totalForwardOffset += cl_firstperson_body_slide_offset->value;
	else if( bIsSwimming && cl_firstperson_body_swim_offset )
		totalForwardOffset += cl_firstperson_body_swim_offset->value;
	else if( bDucking && cl_firstperson_body_crouch_offset )
		totalForwardOffset += cl_firstperson_body_crouch_offset->value;

	// Si corre hacia atras, empujar extra hacia atras para compensar inclinacion hacia la camara
	if( bMovingBack && cl_firstperson_body_back_offset )
	{
		float backRatio = ( -s_flSmoothFwdVel - 30.0f ) / 180.0f;
		if( backRatio > 1.0f ) backRatio = 1.0f;
		totalForwardOffset += cl_firstperson_body_back_offset->value * 2.5f * backRatio;
	}

	if( totalForwardOffset != 0.0f )
		VectorMA( vecBaseOrigin, totalForwardOffset, vecFlatForward, vecBaseOrigin );

	if( cl_firstperson_body_z && cl_firstperson_body_z->value != 0.0f )
		vecBaseOrigin[2] += cl_firstperson_body_z->value;
	if( s_bLegsSlideActive && cl_firstperson_body_slide_z )
		vecBaseOrigin[2] += cl_firstperson_body_slide_z->value;
	else if( bIsSwimming && cl_firstperson_body_swim_z )
		vecBaseOrigin[2] += cl_firstperson_body_swim_z->value;

	// Giro de las piernas hacia la direccion de movimiento (como el jugador en tercera persona).
	// cl_firstperson_body_turn: 0 = siempre de frente, 1 = giran hacia donde caminas.
	static float s_flGaitYawOff = 0.0f;
	static float s_flGaitYawTime = 0.0f;
	{
		float yawDt = flNow - s_flGaitYawTime;
		s_flGaitYawTime = flNow;
		if( yawDt < 0.0f || yawDt > 0.25f )
			yawDt = 0.0f;

		float flTurnAmt = cl_firstperson_body_turn ? cl_firstperson_body_turn->value : 0.0f;
		float flTarget = 0.0f;
		if( flTurnAmt > 0.0f && s_flSmoothSpeed2D > 40.0f && !s_bInAir && s_iLegsKickMode == 0 && !s_bLegsSlideActive && !bIsSwimming )
		{
			float moveYaw = atan2f( useVelY, useVelX ) * 57.29578f;
			float rel = AngDiff180( moveYaw - vecViewAngles[1] );
			if( rel > 90.0f ) rel -= 180.0f;        // hacia atras: las piernas siguen mirando al frente
			else if( rel < -90.0f ) rel += 180.0f;
			if( rel > 60.0f ) rel = 60.0f;
			if( rel < -60.0f ) rel = -60.0f;
			flTarget = rel * flTurnAmt;
		}

		float diff = AngDiff180( flTarget - s_flGaitYawOff );
		float maxStep = 540.0f * yawDt;
		if( diff > maxStep ) diff = maxStep;
		if( diff < -maxStep ) diff = -maxStep;
		s_flGaitYawOff += diff;
	}

	// Inicializar la entidad limpia para no heredar interpolacion, blending ni controladores del player real
	memset( &g_PlayerFP, 0, sizeof( g_PlayerFP ) );
	g_PlayerFP.player = 0;
	g_PlayerFP.index = 0;
	g_PlayerFP.model = mod;
	g_PlayerFP.curstate.entityType = ET_NORMAL;
	g_PlayerFP.curstate.number = 0;
	g_PlayerFP.curstate.modelindex = ( modelindex > 0 ) ? modelindex : 0;
	g_PlayerFP.curstate.skin = player->curstate.skin;
	g_PlayerFP.curstate.colormap = player->curstate.colormap;
	g_PlayerFP.curstate.scale = 1.0f;
	g_PlayerFP.curstate.msg_time = flNow;
	g_PlayerFP.curstate.weaponmodel = 0;
	// Control independiente de submodelos en player_legs.mdl (torso, leg_L, leg_R, arm_L, arm_R)
	{
		studiohdr_t *pBodyHdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( mod );
		cl_entity_t *pView = gEngfuncs.GetViewModel();
		bool bHasWeapon = ( pView && pView->model && pView->model->name[0] != 0 );
		bool bIsCrowbar = ( bHasWeapon && ContainsInsensitive( pView->model->name, "crowbar" ) );

		int iLegsBody = 0;
		SetBodyGroupByName( pBodyHdr, iLegsBody, "leg_L", 0 );                                // siempre visible
		SetBodyGroupByName( pBodyHdr, iLegsBody, "leg_R", ( s_iLegsKickMode > 0 ) ? 1 : 0 );  // oculta al patear (v_kick.mdl)
		SetBodyGroupByName( pBodyHdr, iLegsBody, "arm_L", ( !bHasWeapon || bIsCrowbar ) ? 0 : 1 ); // visible sin arma o con palanca
		SetBodyGroupByName( pBodyHdr, iLegsBody, "arm_R", ( !bHasWeapon ) ? 0 : 1 );               // visible solo sin arma
		g_PlayerFP.curstate.body = iLegsBody;
	}
	g_PlayerFP.curstate.movetype = MOVETYPE_NONE;
	g_PlayerFP.curstate.solid = SOLID_NOT;
	g_PlayerFP.curstate.framerate = ( s_flSmoothSpeed2D > 330.0f ) ? 1.15f : 1.0f;
	g_PlayerFP.curstate.effects = 0;
	g_PlayerFP.curstate.rendermode = kRenderNormal;
	g_PlayerFP.curstate.renderamt = 255;
	g_PlayerFP.curstate.renderfx = kRenderFxNone;
	g_PlayerFP.curstate.controller[0] = 127;
	g_PlayerFP.curstate.controller[1] = 127;
	g_PlayerFP.curstate.controller[2] = 127;
	g_PlayerFP.curstate.controller[3] = 127;
	g_PlayerFP.latched.prevcontroller[0] = 127;
	g_PlayerFP.latched.prevcontroller[1] = 127;
	g_PlayerFP.latched.prevcontroller[2] = 127;
	g_PlayerFP.latched.prevcontroller[3] = 127;

	// Posicion y orientacion siempre fijas al centro/adelante mirando con la camara
	float finalLegYaw = vecViewAngles[1] + s_flGaitYawOff;
	VectorCopy( vecBaseOrigin, g_PlayerFP.origin );
	VectorCopy( vecBaseOrigin, g_PlayerFP.curstate.origin );
	VectorCopy( vecBaseOrigin, g_PlayerFP.prevstate.origin );
	VectorCopy( vecBaseOrigin, g_PlayerFP.latched.prevorigin );

	g_PlayerFP.angles[0] = 0.0f;
	g_PlayerFP.angles[1] = finalLegYaw;
	g_PlayerFP.angles[2] = 0.0f;
	g_PlayerFP.curstate.angles[0] = 0.0f;
	g_PlayerFP.curstate.angles[1] = finalLegYaw;
	g_PlayerFP.curstate.angles[2] = 0.0f;
	g_PlayerFP.prevstate.angles[0] = 0.0f;
	g_PlayerFP.prevstate.angles[1] = finalLegYaw;
	g_PlayerFP.prevstate.angles[2] = 0.0f;
	g_PlayerFP.latched.prevangles[0] = 0.0f;
	g_PlayerFP.latched.prevangles[1] = finalLegYaw;
	g_PlayerFP.latched.prevangles[2] = 0.0f;

	int seqRun2 = FindSequenceByName( mod, "run2" );
	if( seqRun2 < 0 ) seqRun2 = FindSequenceByName( mod, "run" );
	if( seqRun2 < 0 ) seqRun2 = FindSequenceByName( mod, "sprint" );
	if( seqRun2 < 0 ) seqRun2 = FindSequenceBySub( mod, "run" );

	int seqRun1 = FindSequenceByName( mod, "run1" );
	if( seqRun1 < 0 ) seqRun1 = FindSequenceByName( mod, "walk" );
	if( seqRun1 < 0 ) seqRun1 = FindSequenceByName( mod, "walk1" );
	if( seqRun1 < 0 ) seqRun1 = FindSequenceBySub( mod, "walk" );
	if( seqRun1 < 0 ) seqRun1 = seqRun2;

	int seqIdle = FindSequenceByName( mod, "idle1" );
	if( seqIdle < 0 ) seqIdle = FindSequenceByName( mod, "idle" );
	if( seqIdle < 0 ) seqIdle = FindSequenceBySub( mod, "idle" );
	if( seqIdle < 0 ) seqIdle = 0;

	int seqJump = FindSequenceByName( mod, "jump" );
	if( seqJump < 0 ) seqJump = FindSequenceByName( mod, "hop" );
	if( seqJump < 0 ) seqJump = FindSequenceBySub( mod, "jump" );

	int seqSlide = FindSequenceByName( mod, "slide" );
	if( seqSlide < 0 ) seqSlide = FindSequenceBySub( mod, "slide" );

	int seqSwim = FindSequenceByName( mod, "swim" );
	if( seqSwim < 0 ) seqSwim = FindSequenceBySub( mod, "swim" );
	int seqTread = FindSequenceByName( mod, "treadwater" );
	if( seqTread < 0 ) seqTread = FindSequenceBySub( mod, "tread" );

	int seqCrouchIdle = FindSequenceByName( mod, "crouch_idle" );
	if( seqCrouchIdle < 0 ) seqCrouchIdle = FindSequenceByName( mod, "duck_idle" );
	if( seqCrouchIdle < 0 ) seqCrouchIdle = FindSequenceByName( mod, "crouch" );
	if( seqCrouchIdle < 0 ) seqCrouchIdle = FindSequenceBySub( mod, "crouch" );

	int seqCrouchWalk = FindSequenceByName( mod, "crouch_walk" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "crawl" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "crouchwalk" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "crouch_run" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "crouchrun" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "walk_crouch" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "run_crouch" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "crouch_move" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "duck_walk" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "duckwalk" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceByName( mod, "crouch2" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceBySub( mod, "crawl" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceBySub( mod, "crouch_w" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceBySub( mod, "crouch_r" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceBySub( mod, "crouch_m" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindSequenceBySub( mod, "duck_w" );
	if( seqCrouchWalk < 0 ) seqCrouchWalk = FindOtherCrouchSeq( mod, seqCrouchIdle );

	int targetSeq = seqIdle;
	bool bIsJumpSeq = false;
	bool bIsSlideSeq = false;
	if( s_bLegsSlideActive && seqSlide >= 0 )
	{
		targetSeq = seqSlide;
		bIsSlideSeq = true;
	}
	else if( iWaterLevel >= 2 && s_bInAir && ( seqSwim >= 0 || seqTread >= 0 ) )
	{
		// nadando / flotando
		if( s_flSmoothSpeed2D > 20.0f && seqSwim >= 0 )
			targetSeq = seqSwim;
		else if( seqTread >= 0 )
			targetSeq = seqTread;
		else
			targetSeq = seqSwim;
	}
	else if( bDucking )
	{
		if( s_flSmoothSpeed2D > 18.0f && seqCrouchWalk >= 0 )
			targetSeq = seqCrouchWalk;
		else if( seqCrouchIdle >= 0 )
			targetSeq = seqCrouchIdle;
	}
	else if( s_bInAir && seqJump >= 0 )
	{
		targetSeq = seqJump;
		bIsJumpSeq = true;
	}
	else if( bMovingBack && s_flSmoothSpeed2D > 22.0f && seqRun1 >= 0 )
	{
		targetSeq = seqRun1;
	}
	else if( s_flSmoothSpeed2D > 200.0f && seqRun2 >= 0 )
	{
		targetSeq = seqRun2;
	}
	else if( s_flSmoothSpeed2D > 22.0f && seqRun1 >= 0 )
	{
		targetSeq = seqRun1;
	}

	// ---------- Animacion ----------
	// El paso avanza segun la DISTANCIA recorrida (pies pegados al suelo, como el gaitframe del jugador)
	// y al cambiar de secuencia se mezcla durante 0.2s (antes cambiaba de golpe).
	static int   s_iCurSeq = -1;
	static int   s_iPrevSeq = -1;
	static float s_flPrevFrame = 0.0f;
	static float s_flSeqChangeTime = -10.0f;
	static float s_flPhase = 0.0f;
	static float s_flLastAnimNow = 0.0f;

	studiohdr_t *phdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( mod );

	float animDt = flNow - s_flLastAnimNow;
	s_flLastAnimNow = flNow;
	if( animDt < 0.0f || animDt > 0.25f )
		animDt = 0.0f;

	mstudioseqdesc_t *pCurDesc = NULL;
	if( phdr && targetSeq >= 0 && targetSeq < phdr->numseq )
		pCurDesc = (mstudioseqdesc_t *)( (byte *)phdr + phdr->seqindex ) + targetSeq;

	const bool bLocomotion = ( targetSeq >= 0 && ( targetSeq == seqRun1 || targetSeq == seqRun2 || targetSeq == seqCrouchWalk ) );

	if( targetSeq != s_iCurSeq )
	{
		bool bPrevLoco = ( s_iCurSeq >= 0 && ( s_iCurSeq == seqRun1 || s_iCurSeq == seqRun2 || s_iCurSeq == seqCrouchWalk ) );

		// guardar la pose de la secuencia anterior para mezclar
		if( s_iCurSeq >= 0 && phdr && s_iCurSeq < phdr->numseq )
		{
			mstudioseqdesc_t *pOld = (mstudioseqdesc_t *)( (byte *)phdr + phdr->seqindex ) + s_iCurSeq;
			s_iPrevSeq = s_iCurSeq;
			s_flPrevFrame = s_flPhase * ( pOld->numframes > 1 ? (float)( pOld->numframes - 1 ) : 0.0f );
			s_flSeqChangeTime = flNow;
		}

		// entre secuencias de locomocion se conserva la fase del paso; el resto empieza de cero
		if( !( bLocomotion && bPrevLoco ) )
			s_flPhase = 0.0f;

		s_iCurSeq = targetSeq;
	}

	if( pCurDesc && pCurDesc->numframes > 1 )
	{
		float flFrames = (float)( pCurDesc->numframes - 1 );

		if( bIsSlideSeq && s_flLegsSlideDur > 0.05f )
		{
			s_flPhase = ( flNow - s_flLegsSlideStart ) / s_flLegsSlideDur;
			if( s_flPhase < 0.0f ) s_flPhase = 0.0f;
			if( s_flPhase > 0.999f ) s_flPhase = 0.999f;          // sin loop: queda agachado al final
		}
		else
		{
			if( bLocomotion && pCurDesc->linearmovement[0] > 1.0f )
				s_flPhase += ( s_flSmoothSpeed2D * animDt ) / pCurDesc->linearmovement[0];   // por distancia
			else if( pCurDesc->fps > 0.0f )
				s_flPhase += ( animDt * pCurDesc->fps ) / flFrames;                           // por tiempo

			if( bIsJumpSeq )
			{
				if( s_flPhase > 0.999f ) s_flPhase = 0.999f;          // el salto se queda en el ultimo frame
			}
			else
			{
				s_flPhase -= floorf( s_flPhase );                      // bucle
			}
		}
	}
	else
	{
		s_flPhase = 0.0f;
	}

	g_PlayerFP.curstate.sequence = targetSeq;
	g_PlayerFP.curstate.gaitsequence = targetSeq;
	g_PlayerFP.curstate.framerate = 0.0f;                          // el avance lo controlamos nosotros
	g_PlayerFP.curstate.frame = s_flPhase * 256.0f;                // frame va de 0 a 255
	g_PlayerFP.curstate.animtime = flNow;
	g_PlayerFP.latched.prevanimtime = flNow;

	if( s_iPrevSeq >= 0 && ( flNow - s_flSeqChangeTime ) < 0.2f )
	{
		// mezcla desde la secuencia anterior
		g_PlayerFP.latched.prevsequence = s_iPrevSeq;
		g_PlayerFP.latched.prevframe = s_flPrevFrame;
		g_PlayerFP.latched.sequencetime = s_flSeqChangeTime;
	}
	else
	{
		g_PlayerFP.latched.prevsequence = targetSeq;
		g_PlayerFP.latched.prevframe = ( pCurDesc && pCurDesc->numframes > 1 ) ? s_flPhase * (float)( pCurDesc->numframes - 1 ) : 0.0f;
		g_PlayerFP.latched.sequencetime = 0.0f;
	}

	static bool s_bInfoReported = false;
	if( !s_bInfoReported )
	{
		s_bInfoReported = true;
		gEngfuncs.Con_Printf( "[legs] OK modelo cargado: index=%d numseq=%d bodyparts=%d idle=%d walk=%d run=%d jump=%d crouch_idle=%d crouch_walk=%d\n",
			modelindex, phdr ? phdr->numseq : -1, phdr ? phdr->numbodyparts : -1, seqIdle, seqRun1, seqRun2, seqJump, seqCrouchIdle, seqCrouchWalk );
		if( phdr && phdr->numbodyparts > 0 )
		{
			mstudiobodyparts_t *pb = (mstudiobodyparts_t *)( (byte *)phdr + phdr->bodypartindex );
			for( int i = 0; i < phdr->numbodyparts && i < 16; i++ )
				gEngfuncs.Con_Printf( "[legs] bodypart[%d] = '%s' (models=%d base=%d)\n",
					i, pb[i].name, pb[i].nummodels, pb[i].base );
		}
		if( phdr )
		{
			mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( (byte *)phdr + phdr->seqindex );
			for( int i = 0; i < phdr->numseq && i < 64; i++ )
				gEngfuncs.Con_Printf( "[legs] seq[%d] = '%s' (fps=%.1f frames=%d flags=%d)\n",
					i, pseq[i].label, pseq[i].fps, pseq[i].numframes, pseq[i].flags );
		}
	}

	g_PlayerFP.curstate.effects = IsFirstPersonShadowActive() ? EF_NOSHADOW : 0;
	gEngfuncs.CL_CreateVisibleEntity( ET_NORMAL, &g_PlayerFP );
}


static void UpdateFirstPersonShadow( void )
{
	if( !IsFirstPersonShadowActive() )
		return;

	cl_entity_t *player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return;

	if( !cl_fp_shadow_z )
		cl_fp_shadow_z = gEngfuncs.pfnRegisterVariable( "cl_fp_shadow_z", "0", FCVAR_ARCHIVE );

	// Resolver el modelo real del jugador (soporta skins / modelos custom)
	static char s_szLastModel[128] = "";
	static struct model_s *s_pCachedMod = NULL;
	static int s_iCachedModIdx = 0;

	char szModelName[64] = "";
	hud_player_info_t hpi;
	memset( &hpi, 0, sizeof( hpi ) );
	gEngfuncs.pfnGetPlayerInfo( player->index, &hpi );
	if( hpi.model && hpi.model[0] )
		strncpy( szModelName, hpi.model, sizeof( szModelName ) - 1 );

	char szWantPath[128];
	if( szModelName[0] )
		snprintf( szWantPath, sizeof( szWantPath ), "models/player/%s/%s.mdl", szModelName, szModelName );
	else
		strncpy( szWantPath, "models/player.mdl", sizeof( szWantPath ) - 1 );
	szWantPath[sizeof( szWantPath ) - 1] = 0;

	float flNowCheck = gEngfuncs.GetClientTime();
	static float s_flLastShadowTime = -1.0f;
	if( flNowCheck < s_flLastShadowTime || ( flNowCheck - s_flLastShadowTime ) > 2.0f )
	{
		s_pCachedMod = NULL;
		s_iCachedModIdx = 0;
		s_szLastModel[0] = 0;
	}
	s_flLastShadowTime = flNowCheck;

	if( strcmp( s_szLastModel, szWantPath ) != 0 || !s_pCachedMod || s_iCachedModIdx <= 0 )
	{
		strncpy( s_szLastModel, szWantPath, sizeof( s_szLastModel ) - 1 );
		s_szLastModel[sizeof( s_szLastModel ) - 1] = 0;

		s_iCachedModIdx = 0;
		s_pCachedMod = gEngfuncs.CL_LoadModel( szWantPath, &s_iCachedModIdx );
		if( !s_pCachedMod )
			s_pCachedMod = IEngineStudio.Mod_ForName( szWantPath, 0 );

		if( !s_pCachedMod && strcmp( szWantPath, "models/player.mdl" ) != 0 )
		{
			s_iCachedModIdx = 0;
			s_pCachedMod = gEngfuncs.CL_LoadModel( "models/player.mdl", &s_iCachedModIdx );
			if( !s_pCachedMod )
				s_pCachedMod = IEngineStudio.Mod_ForName( "models/player.mdl", 0 );
		}
	}

	if( !s_pCachedMod )
		return;

	float flNow = gEngfuncs.GetClientTime();
	vec3_t vecViewAngles, vecViewOfs, vecRawOrg;
	gEngfuncs.GetViewAngles( vecViewAngles );
	gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( vecViewOfs );

	if( s_flPredictedTime > 0.0f && ( flNow - s_flPredictedTime ) < 0.1f && Length( s_vecPredictedOrigin ) > 0.01f )
	{
		VectorCopy( s_vecPredictedOrigin, vecRawOrg );
	}
	else if( Length( player->origin ) > 0.01f )
	{
		VectorCopy( player->origin, vecRawOrg );
	}
	else if( Length( v_origin ) > 0.01f )
	{
		VectorSubtract( v_origin, vecViewOfs, vecRawOrg );
	}
	else
	{
		VectorCopy( player->origin, vecRawOrg );
	}

	bool bDucking = ( player->curstate.usehull == 1 ) || ( vecViewOfs[2] < 20.0f );
	if( cl_fp_shadow_z && cl_fp_shadow_z->value != 0.0f )
		vecRawOrg[2] += cl_fp_shadow_z->value;

	static vec3_t s_vecShPrevOrg( 0.0f, 0.0f, 0.0f );
	static float s_flShPrevTime = 0.0f;
	static bool s_bShHasPrev = false;
	static float s_flShSmoothSpeed = 0.0f;
	float dt = flNow - s_flShPrevTime;
	float flSpeed2D = 0.0f;
	if( s_bShHasPrev && dt > 0.0001f && dt < 0.25f )
	{
		float dx = ( vecRawOrg[0] - s_vecShPrevOrg[0] ) / dt;
		float dy = ( vecRawOrg[1] - s_vecShPrevOrg[1] ) / dt;
		flSpeed2D = sqrtf( dx * dx + dy * dy );
	}
	VectorCopy( vecRawOrg, s_vecShPrevOrg );
	s_flShPrevTime = flNow;
	s_bShHasPrev = true;

	float entSpd = sqrtf( player->curstate.velocity[0] * player->curstate.velocity[0] + player->curstate.velocity[1] * player->curstate.velocity[1] );
	if( entSpd > flSpeed2D ) flSpeed2D = entSpd;
	s_flShSmoothSpeed += ( flSpeed2D - s_flShSmoothSpeed ) * 0.45f;

	static bool s_bShInAir = false;
	{
		float traceDepth = s_bShInAir ? 4.0f : 11.0f;
		vec3_t vecTraceEnd( vecRawOrg[0], vecRawOrg[1], vecRawOrg[2] - traceDepth );
		pmtrace_t groundTr;
		gEngfuncs.pEventAPI->EV_PushPMStates();
		gEngfuncs.pEventAPI->EV_SetTraceHull( bDucking ? 1 : 0 );
		gEngfuncs.pEventAPI->EV_PlayerTrace( vecRawOrg, vecTraceEnd, PM_STUDIO_IGNORE, -1, &groundTr );
		gEngfuncs.pEventAPI->EV_PopPMStates();
		s_bShInAir = ( groundTr.fraction >= 1.0f );
	}

	static struct model_s *s_pSeqMod = NULL;
	static int s_seqIdle = 0, s_seqWalk = 0, s_seqRun = 0, s_seqJump = -1, s_seqCrouchIdle = -1, s_seqCrouchWalk = -1;
	if( s_pSeqMod != s_pCachedMod )
	{
		s_pSeqMod = s_pCachedMod;
		s_seqIdle = FindSequenceByName( s_pCachedMod, "idle1" );
		if( s_seqIdle < 0 ) s_seqIdle = FindSequenceByName( s_pCachedMod, "idle" );
		if( s_seqIdle < 0 ) s_seqIdle = FindSequenceBySub( s_pCachedMod, "idle" );
		if( s_seqIdle < 0 ) s_seqIdle = 0;

		s_seqRun = FindSequenceByName( s_pCachedMod, "run" );
		if( s_seqRun < 0 ) s_seqRun = FindSequenceByName( s_pCachedMod, "run2" );
		if( s_seqRun < 0 ) s_seqRun = FindSequenceBySub( s_pCachedMod, "run" );
		if( s_seqRun < 0 ) s_seqRun = s_seqIdle;

		s_seqWalk = FindSequenceByName( s_pCachedMod, "walk" );
		if( s_seqWalk < 0 ) s_seqWalk = FindSequenceByName( s_pCachedMod, "run1" );
		if( s_seqWalk < 0 ) s_seqWalk = FindSequenceBySub( s_pCachedMod, "walk" );
		if( s_seqWalk < 0 ) s_seqWalk = s_seqRun;

		s_seqJump = FindSequenceByName( s_pCachedMod, "jump" );
		if( s_seqJump < 0 ) s_seqJump = FindSequenceBySub( s_pCachedMod, "jump" );

		s_seqCrouchIdle = FindSequenceByName( s_pCachedMod, "crouch_idle" );
		if( s_seqCrouchIdle < 0 ) s_seqCrouchIdle = FindSequenceBySub( s_pCachedMod, "crouch_idle" );
		if( s_seqCrouchIdle < 0 ) s_seqCrouchIdle = FindSequenceByName( s_pCachedMod, "crouch" );

		s_seqCrouchWalk = FindSequenceByName( s_pCachedMod, "crouch_walk" );
		if( s_seqCrouchWalk < 0 ) s_seqCrouchWalk = FindSequenceBySub( s_pCachedMod, "crouch_w" );
		if( s_seqCrouchWalk < 0 ) s_seqCrouchWalk = FindSequenceBySub( s_pCachedMod, "crawl" );
		if( s_seqCrouchWalk < 0 ) s_seqCrouchWalk = s_seqCrouchIdle;
	}

	int targetSeq = s_seqIdle;
	bool bIsJump = false;
	if( bDucking )
		targetSeq = ( s_flShSmoothSpeed > 18.0f && s_seqCrouchWalk >= 0 ) ? s_seqCrouchWalk : ( ( s_seqCrouchIdle >= 0 ) ? s_seqCrouchIdle : s_seqIdle );
	else if( s_bShInAir && s_seqJump >= 0 )
	{
		targetSeq = s_seqJump;
		bIsJump = true;
	}
	else if( s_flShSmoothSpeed > 180.0f )
		targetSeq = s_seqRun;
	else if( s_flShSmoothSpeed > 22.0f )
		targetSeq = s_seqWalk;

	static int s_iShCurSeq = -1, s_iShPrevSeq = -1;
	static float s_flShPhase = 0.0f, s_flShPrevFrame = 0.0f, s_flShSeqChangeTime = -10.0f, s_flShLastAnim = 0.0f;
	float animDt = flNow - s_flShLastAnim;
	s_flShLastAnim = flNow;
	if( animDt < 0.0f || animDt > 0.25f ) animDt = 0.0f;

	studiohdr_t *phdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( s_pCachedMod );
	mstudioseqdesc_t *pCurDesc = NULL;
	if( phdr && targetSeq >= 0 && targetSeq < phdr->numseq )
		pCurDesc = (mstudioseqdesc_t *)( (byte *)phdr + phdr->seqindex ) + targetSeq;

	if( targetSeq != s_iShCurSeq )
	{
		if( s_iShCurSeq >= 0 && phdr && s_iShCurSeq < phdr->numseq )
		{
			mstudioseqdesc_t *pOld = (mstudioseqdesc_t *)( (byte *)phdr + phdr->seqindex ) + s_iShCurSeq;
			s_iShPrevSeq = s_iShCurSeq;
			s_flShPrevFrame = s_flShPhase * ( pOld->numframes > 1 ? (float)( pOld->numframes - 1 ) : 0.0f );
			s_flShSeqChangeTime = flNow;
		}
		s_flShPhase = 0.0f;
		s_iShCurSeq = targetSeq;
	}

	if( pCurDesc && pCurDesc->numframes > 1 )
	{
		float flFrames = (float)( pCurDesc->numframes - 1 );
		if( !bIsJump && targetSeq != s_seqIdle && targetSeq != s_seqCrouchIdle && pCurDesc->linearmovement[0] > 1.0f )
			s_flShPhase += ( s_flShSmoothSpeed * animDt ) / pCurDesc->linearmovement[0];
		else if( pCurDesc->fps > 0.0f )
			s_flShPhase += ( animDt * pCurDesc->fps ) / flFrames;

		if( bIsJump )
		{
			if( s_flShPhase > 0.999f ) s_flShPhase = 0.999f;
		}
		else
			s_flShPhase -= floorf( s_flShPhase );
	}
	else
		s_flShPhase = 0.0f;

	memset( &g_PlayerShadow, 0, sizeof( g_PlayerShadow ) );
	g_PlayerShadow.player = 0;
	g_PlayerShadow.index = 0;
	g_PlayerShadow.model = s_pCachedMod;
	g_PlayerShadow.curstate.entityType = ET_NORMAL;
	g_PlayerShadow.curstate.number = 0;
	g_PlayerShadow.curstate.modelindex = s_iCachedModIdx;
	g_PlayerShadow.curstate.skin = player->curstate.skin;
	g_PlayerShadow.curstate.body = player->curstate.body;
	g_PlayerShadow.curstate.colormap = player->curstate.colormap;
	g_PlayerShadow.curstate.scale = 1.0f;
	g_PlayerShadow.curstate.msg_time = flNow;
	g_PlayerShadow.curstate.movetype = MOVETYPE_NONE;
	g_PlayerShadow.curstate.solid = SOLID_NOT;
	g_PlayerShadow.curstate.effects = 0;
	g_PlayerShadow.curstate.rendermode = kRenderNormal;
	g_PlayerShadow.curstate.renderamt = 255;
	g_PlayerShadow.curstate.renderfx = kRenderFxHloeShadowOnly;
	g_PlayerShadow.curstate.controller[0] = 127;
	g_PlayerShadow.curstate.controller[1] = 127;
	g_PlayerShadow.curstate.controller[2] = 127;
	g_PlayerShadow.curstate.controller[3] = 127;
	g_PlayerShadow.curstate.blending[0] = 127;
	g_PlayerShadow.curstate.blending[1] = 127;
	g_PlayerShadow.latched.prevcontroller[0] = 127;
	g_PlayerShadow.latched.prevcontroller[1] = 127;
	g_PlayerShadow.latched.prevcontroller[2] = 127;
	g_PlayerShadow.latched.prevcontroller[3] = 127;
	g_PlayerShadow.latched.prevblending[0] = 127;
	g_PlayerShadow.latched.prevblending[1] = 127;

	VectorCopy( vecRawOrg, g_PlayerShadow.origin );
	VectorCopy( vecRawOrg, g_PlayerShadow.curstate.origin );
	VectorCopy( vecRawOrg, g_PlayerShadow.prevstate.origin );
	VectorCopy( vecRawOrg, g_PlayerShadow.latched.prevorigin );

	g_PlayerShadow.angles[0] = 0.0f;
	g_PlayerShadow.angles[1] = vecViewAngles[1];
	g_PlayerShadow.angles[2] = 0.0f;
	g_PlayerShadow.curstate.angles[0] = 0.0f;
	g_PlayerShadow.curstate.angles[1] = vecViewAngles[1];
	g_PlayerShadow.curstate.angles[2] = 0.0f;
	g_PlayerShadow.prevstate.angles[0] = 0.0f;
	g_PlayerShadow.prevstate.angles[1] = vecViewAngles[1];
	g_PlayerShadow.prevstate.angles[2] = 0.0f;
	g_PlayerShadow.latched.prevangles[0] = 0.0f;
	g_PlayerShadow.latched.prevangles[1] = vecViewAngles[1];
	g_PlayerShadow.latched.prevangles[2] = 0.0f;

	g_PlayerShadow.curstate.sequence = targetSeq;
	g_PlayerShadow.curstate.gaitsequence = targetSeq;
	g_PlayerShadow.curstate.framerate = 0.0f;
	g_PlayerShadow.curstate.frame = s_flShPhase * 256.0f;
	g_PlayerShadow.curstate.animtime = flNow;
	g_PlayerShadow.latched.prevanimtime = flNow;

	if( s_iShPrevSeq >= 0 && ( flNow - s_flShSeqChangeTime ) < 0.2f )
	{
		g_PlayerShadow.latched.prevsequence = s_iShPrevSeq;
		g_PlayerShadow.latched.prevframe = s_flShPrevFrame;
		g_PlayerShadow.latched.sequencetime = s_flShSeqChangeTime;
	}
	else
	{
		g_PlayerShadow.latched.prevsequence = targetSeq;
		g_PlayerShadow.latched.prevframe = ( pCurDesc && pCurDesc->numframes > 1 ) ? s_flShPhase * (float)( pCurDesc->numframes - 1 ) : 0.0f;
		g_PlayerShadow.latched.sequencetime = 0.0f;
	}

	gEngfuncs.CL_CreateVisibleEntity( ET_NORMAL, &g_PlayerShadow );
}

static void UpdateFirstPersonKick( void )
{
	if( s_iLegsKickMode <= 0 )
		return;

	if( !g_iAlive || g_iUser1 || CL_IsThirdPerson() )
		return;

	cl_entity_t *player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return;

	static struct model_s *s_pKickMod = NULL;
	static int s_iKickModIdx = 0;
	static bool s_bKickReported = false;
	if( !s_pKickMod || s_iKickModIdx <= 0 )
	{
		s_pKickMod = gEngfuncs.CL_LoadModel( "models/v_kick.mdl", &s_iKickModIdx );
		if( !s_pKickMod )
			s_pKickMod = IEngineStudio.Mod_ForName( "models/v_kick.mdl", 0 );
		if( !s_pKickMod )
		{
			if( !s_bKickReported )
			{
				s_bKickReported = true;
				gEngfuncs.Con_Printf( "[kick] NO se pudo cargar models/v_kick.mdl\n" );
			}
			s_iLegsKickMode = 0;
			return;
		}
	}

	float flNow = gEngfuncs.GetClientTime();
	if( flNow < s_flLegsKickStart )
		s_flLegsKickStart = flNow;

	int iWantSeq = ( s_iLegsKickMode == 2 ) ? 1 : 0; // 0 = kick (miss, 11f), 1 = kickhit (hit, 16f)
	studiohdr_t *phdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( s_pKickMod );
	if( !s_bKickReported )
	{
		s_bKickReported = true;
		gEngfuncs.Con_Printf( "[kick] OK models/v_kick.mdl cargado index=%d numseq=%d\n", s_iKickModIdx, phdr ? phdr->numseq : -1 );
	}
	if( phdr && iWantSeq >= phdr->numseq )
		iWantSeq = 0;

	mstudioseqdesc_t *pDesc = NULL;
	if( phdr && iWantSeq >= 0 && iWantSeq < phdr->numseq )
		pDesc = (mstudioseqdesc_t *)( (byte *)phdr + phdr->seqindex ) + iWantSeq;

	float flAnimLen = ( iWantSeq == 1 ) ? ( 15.0f / 30.0f ) : ( 10.0f / 30.0f );
	if( pDesc && pDesc->fps > 0.0f && pDesc->numframes > 1 )
		flAnimLen = (float)( pDesc->numframes - 1 ) / pDesc->fps;

	if( s_flLegsKickDur <= 0.0f )
		s_flLegsKickDur = flAnimLen + 0.03f;

	float flElapsed = flNow - s_flLegsKickStart;
	if( flElapsed >= s_flLegsKickDur )
	{
		s_iLegsKickMode = 0;
		return;
	}

	float flPhase = ( flAnimLen > 0.001f ) ? ( flElapsed / flAnimLen ) : 0.0f;
	if( flPhase < 0.0f ) flPhase = 0.0f;
	if( flPhase > 1.0f ) flPhase = 1.0f;

	vec3_t vecCamOrg, vecCamAng;
	if( Length( v_origin ) > 0.01f )
	{
		VectorCopy( v_origin, vecCamOrg );
		VectorCopy( v_angles, vecCamAng );
	}
	else
	{
		vec3_t vecViewOfs;
		gEngfuncs.pEventAPI->EV_LocalPlayerViewheight( vecViewOfs );
		VectorAdd( player->origin, vecViewOfs, vecCamOrg );
		gEngfuncs.GetViewAngles( vecCamAng );
	}

	memset( &g_KickViewEnt, 0, sizeof( g_KickViewEnt ) );
	g_KickViewEnt.player = 0;
	g_KickViewEnt.index = 0;
	g_KickViewEnt.model = s_pKickMod;
	g_KickViewEnt.curstate.entityType = ET_NORMAL;
	g_KickViewEnt.curstate.number = 0;
	g_KickViewEnt.curstate.modelindex = ( s_iKickModIdx > 0 ) ? s_iKickModIdx : 0;
	g_KickViewEnt.curstate.skin = 0;
	g_KickViewEnt.curstate.body = 0;
	g_KickViewEnt.curstate.scale = 1.0f;
	g_KickViewEnt.curstate.msg_time = flNow;
	g_KickViewEnt.curstate.movetype = MOVETYPE_NONE;
	g_KickViewEnt.curstate.solid = SOLID_NOT;
	g_KickViewEnt.curstate.effects = EF_NOSHADOW;
	g_KickViewEnt.curstate.rendermode = kRenderNormal;
	g_KickViewEnt.curstate.renderamt = 255;
	g_KickViewEnt.curstate.renderfx = kRenderFxNone;
	g_KickViewEnt.curstate.controller[0] = 127;
	g_KickViewEnt.curstate.controller[1] = 127;
	g_KickViewEnt.curstate.controller[2] = 127;
	g_KickViewEnt.curstate.controller[3] = 127;
	g_KickViewEnt.latched.prevcontroller[0] = 127;
	g_KickViewEnt.latched.prevcontroller[1] = 127;
	g_KickViewEnt.latched.prevcontroller[2] = 127;
	g_KickViewEnt.latched.prevcontroller[3] = 127;

	VectorCopy( vecCamOrg, g_KickViewEnt.origin );
	VectorCopy( vecCamOrg, g_KickViewEnt.curstate.origin );
	VectorCopy( vecCamOrg, g_KickViewEnt.prevstate.origin );
	VectorCopy( vecCamOrg, g_KickViewEnt.latched.prevorigin );

	// Pitch invertido para coincidir con el sistema de viewmodels de GoldSrc/Xash3D
	vec3_t vecEntAng;
	vecEntAng[0] = -vecCamAng[0];
	vecEntAng[1] =  vecCamAng[1];
	vecEntAng[2] =  vecCamAng[2];
	VectorCopy( vecEntAng, g_KickViewEnt.angles );
	VectorCopy( vecEntAng, g_KickViewEnt.curstate.angles );
	VectorCopy( vecEntAng, g_KickViewEnt.prevstate.angles );
	VectorCopy( vecEntAng, g_KickViewEnt.latched.prevangles );

	g_KickViewEnt.curstate.sequence = iWantSeq;
	g_KickViewEnt.curstate.gaitsequence = 0;
	g_KickViewEnt.curstate.framerate = 0.0f;
	g_KickViewEnt.curstate.frame = flPhase * 255.0f;
	g_KickViewEnt.curstate.animtime = flNow;
	g_KickViewEnt.latched.prevanimtime = flNow;
	g_KickViewEnt.latched.prevsequence = iWantSeq;
	g_KickViewEnt.latched.prevframe = ( pDesc && pDesc->numframes > 1 ) ? flPhase * (float)( pDesc->numframes - 1 ) : 0.0f;
	g_KickViewEnt.latched.sequencetime = 0.0f;

	// ET_NORMAL se dibuja antes de limpiar el Z-buffer para el viewmodel:
	// el arma v_ SIEMPRE queda por encima de v_kick.mdl
	gEngfuncs.CL_CreateVisibleEntity( ET_NORMAL, &g_KickViewEnt );
}

extern "C"
{
	int DLLEXPORT HUD_AddEntity( int type, struct cl_entity_s *ent, const char *modelname );
	void DLLEXPORT HUD_CreateEntities( void );
	void DLLEXPORT HUD_StudioEvent( const struct mstudioevent_s *event, const struct cl_entity_s *entity );
	void DLLEXPORT HUD_TxferLocalOverrides( struct entity_state_s *state, const struct clientdata_s *client );
	void DLLEXPORT HUD_ProcessPlayerState( struct entity_state_s *dst, const struct entity_state_s *src );
	void DLLEXPORT HUD_TxferPredictionData ( struct entity_state_s *ps, const struct entity_state_s *pps, struct clientdata_s *pcd, const struct clientdata_s *ppcd, struct weapon_data_s *wd, const struct weapon_data_s *pwd );
	void DLLEXPORT HUD_TempEntUpdate( double frametime, double client_time, double cl_gravity, struct tempent_s **ppTempEntFree, struct tempent_s **ppTempEntActive, int ( *Callback_AddVisibleEntity )( struct cl_entity_s *pEntity ), void ( *Callback_TempEntPlaySound )( struct tempent_s *pTemp, float damp ) );
	struct cl_entity_s DLLEXPORT *HUD_GetUserEntity( int index );
}

/*
========================
HUD_AddEntity
	Return 0 to filter entity from visible list for rendering
========================
*/
int DLLEXPORT HUD_AddEntity( int type, struct cl_entity_s *ent, const char *modelname )
{
	if( !cl_firstperson_body )
		cl_firstperson_body = gEngfuncs.pfnRegisterVariable( "cl_firstperson_body", "1", FCVAR_ARCHIVE );

	switch( type )
	{
	case ET_NORMAL:
	case ET_PLAYER:
	case ET_BEAM:
	case ET_TEMPENTITY:
	case ET_FRAGMENTED:
	default:
		break;
	}
	// each frame every entity passes this function, so the overview hooks it to filter the overview entities
	// in spectator mode:
	// each frame every entity passes this function, so the overview hooks 
	// it to filter the overview entities

	// Procesar nuestra linterna clara antes de filtrar al jugador (asi la linterna sigue funcionando)
	UpdateClearFlashlight( ent );

	if( g_iUser1 )
	{
		gHUD.m_Spectator.AddOverviewEntity( type, ent, modelname );

		if( (	g_iUser1 == OBS_IN_EYE || gHUD.m_Spectator.m_pip->value == INSET_IN_EYE ) &&
				ent->index == g_iUser2 )
			return 0;	// don't draw the player we are following in eye
	}

	// Ocultar siempre el modelo real del jugador (y su p_model) en primera persona cuando player_legs esta activo
	if( cl_firstperson_body && cl_firstperson_body->value > 0.0f &&
		g_iAlive && !g_iUser1 && !CL_IsThirdPerson() )
	{
		cl_entity_t *player = gEngfuncs.GetLocalPlayer();
		if( player && ent == player )
			return 0;
	}

	return 1;
}

/*
=========================
HUD_TxferLocalOverrides

The server sends us our origin with extra precision as part of the clientdata structure, not during the normal
playerstate update in entity_state_t.  In order for these overrides to eventually get to the appropriate playerstate
structure, we need to copy them into the state structure at this point.
=========================
*/
void DLLEXPORT HUD_TxferLocalOverrides( struct entity_state_s *state, const struct clientdata_s *client )
{
	VectorCopy( client->origin, state->origin );
	VectorCopy( client->origin, s_vecPredictedOrigin );
	s_flPredictedTime = gEngfuncs.GetClientTime();

	// Spectator
	state->iuser1 = client->iuser1;
	state->iuser2 = client->iuser2;

	// Duck prevention
	state->iuser3 = client->iuser3;

	// Fire prevention
	state->iuser4 = client->iuser4;
}

/*
=========================
HUD_ProcessPlayerState

We have received entity_state_t for this player over the network.  We need to copy appropriate fields to the
playerstate structure
=========================
*/
void DLLEXPORT HUD_ProcessPlayerState( struct entity_state_s *dst, const struct entity_state_s *src )
{
	// Copy in network data
	VectorCopy( src->origin, dst->origin );
	VectorCopy( src->angles, dst->angles );

	VectorCopy( src->velocity, dst->velocity );

	dst->frame				= src->frame;
	dst->modelindex				= src->modelindex;
	dst->skin				= src->skin;
	dst->effects				= src->effects;
	dst->weaponmodel			= src->weaponmodel;
	dst->movetype				= src->movetype;
	dst->sequence				= src->sequence;
	dst->animtime				= src->animtime;
	
	dst->solid				= src->solid;
	
	dst->rendermode				= src->rendermode;
	dst->renderamt				= src->renderamt;	
	dst->rendercolor.r			= src->rendercolor.r;
	dst->rendercolor.g			= src->rendercolor.g;
	dst->rendercolor.b			= src->rendercolor.b;
	dst->renderfx				= src->renderfx;

	dst->framerate				= src->framerate;
	dst->body				= src->body;

	memcpy( &dst->controller[0], &src->controller[0], 4 * sizeof(byte) );
	memcpy( &dst->blending[0], &src->blending[0], 2 * sizeof(byte) );

	VectorCopy( src->basevelocity, dst->basevelocity );

	dst->friction				= src->friction;
	dst->gravity				= src->gravity;
	dst->gaitsequence			= src->gaitsequence;
	dst->spectator				= src->spectator;
	dst->usehull				= src->usehull;
	dst->playerclass			= src->playerclass;
	dst->team				= src->team;
	dst->colormap				= src->colormap;

	// Save off some data so other areas of the Client DLL can get to it
	cl_entity_t *player = gEngfuncs.GetLocalPlayer();	// Get the local player's index
	if( dst->number == player->index )
	{
		g_iPlayerClass = dst->playerclass;
		g_iTeamNumber = dst->team;

		g_iUser1 = src->iuser1;
		g_iUser2 = src->iuser2;
		g_iUser3 = src->iuser3;
	}
}

/*
=========================
HUD_TxferPredictionData

Because we can predict an arbitrary number of frames before the server responds with an update, we need to be able to copy client side prediction data in
 from the state that the server ack'd receiving, which can be anywhere along the predicted frame path ( i.e., we could predict 20 frames into the future and the server ack's
 up through 10 of those frames, so we need to copy persistent client-side only state from the 10th predicted frame to the slot the server
 update is occupying.
=========================
*/
void DLLEXPORT HUD_TxferPredictionData( struct entity_state_s *ps, const struct entity_state_s *pps, struct clientdata_s *pcd, const struct clientdata_s *ppcd, struct weapon_data_s *wd, const struct weapon_data_s *pwd )
{
	ps->oldbuttons				= pps->oldbuttons;
	ps->flFallVelocity			= pps->flFallVelocity;
	ps->iStepLeft				= pps->iStepLeft;
	ps->playerclass				= pps->playerclass;

	pcd->viewmodel				= ppcd->viewmodel;
	pcd->m_iId				= ppcd->m_iId;
	pcd->ammo_shells			= ppcd->ammo_shells;
	pcd->ammo_nails				= ppcd->ammo_nails;
	pcd->ammo_cells				= ppcd->ammo_cells;
	pcd->ammo_rockets			= ppcd->ammo_rockets;
	pcd->m_flNextAttack			= ppcd->m_flNextAttack;
	pcd->fov				= ppcd->fov;
	pcd->weaponanim				= ppcd->weaponanim;
	pcd->tfstate				= ppcd->tfstate;
	pcd->maxspeed				= ppcd->maxspeed;

	pcd->deadflag				= ppcd->deadflag;

	// Spectating or not dead == get control over view angles.
	g_iAlive = ( ppcd->iuser1 || ( pcd->deadflag == DEAD_NO ) ) ? 1 : 0;

	// Spectator
	pcd->iuser1					= ppcd->iuser1;
	pcd->iuser2					= ppcd->iuser2;

	// Duck prevention
	pcd->iuser3 = ppcd->iuser3;

	if( gEngfuncs.IsSpectateOnly() )
	{
		// in specator mode we tell the engine who we want to spectate and how
		// iuser3 is not used for duck prevention (since the spectator can't duck at all)
		pcd->iuser1 = g_iUser1;	// observer mode
		pcd->iuser2 = g_iUser2; // first target
		pcd->iuser3 = g_iUser3; // second target
	}

	// Fire prevention
	pcd->iuser4 					= ppcd->iuser4;

	pcd->fuser2					= ppcd->fuser2;
	pcd->fuser3					= ppcd->fuser3;

	VectorCopy( ppcd->vuser1, pcd->vuser1 );
	VectorCopy( ppcd->vuser2, pcd->vuser2 );
	VectorCopy( ppcd->vuser3, pcd->vuser3 );
	VectorCopy( ppcd->vuser4, pcd->vuser4 );

	memcpy( wd, pwd, MAX_WEAPONS * sizeof(weapon_data_t) );
}

#if BEAM_TEST
// Note can't index beam[0] in Beam callback, so don't use that index
// Room for 1 beam ( 0 can't be used )
static cl_entity_t beams[2];

void BeamEndModel( void )
{
	cl_entity_t *player, *model;
	int modelindex;
	struct model_s *mod;

	// Load it up with some bogus data
	player = gEngfuncs.GetLocalPlayer();
	if( !player )
		return;

	mod = gEngfuncs.CL_LoadModel( "models/sentry3.mdl", &modelindex );
	if( !mod )
		return;

	// Slot 1
	model = &beams[1];

	*model = *player;
	model->player = 0;
	model->model = mod;
	model->curstate.modelindex = modelindex;

	// Move it out a bit
	model->origin[0] = player->origin[0] - 100;
	model->origin[1] = player->origin[1];

	model->attachment[0] = model->origin;
	model->attachment[1] = model->origin;
	model->attachment[2] = model->origin;
	model->attachment[3] = model->origin;

	gEngfuncs.CL_CreateVisibleEntity( ET_NORMAL, model );
}

void Beams( void )
{
	static float lasttime;
	float curtime;
	struct model_s *mod;
	int index;

	BeamEndModel();

	curtime = gEngfuncs.GetClientTime();
	float end[3];

	if( ( curtime - lasttime ) < 10.0 )
		return;

	mod = gEngfuncs.CL_LoadModel( "sprites/laserbeam.spr", &index );
	if( !mod )
		return;

	lasttime = curtime;

	end[0] = v_origin.x + 100;
	end[1] = v_origin.y + 100;
	end[2] = v_origin.z;

	BEAM *p1;
	p1 = gEngfuncs.pEfxAPI->R_BeamEntPoint( -1, end, index,
		10.0, 2.0, 0.3, 1.0, 5.0, 0.0, 1.0, 1.0, 1.0, 1.0 );
}
#endif

/*
=========================
HUD_CreateEntities
	
Gives us a chance to add additional entities to the render this frame
=========================
*/
void DLLEXPORT HUD_CreateEntities( void )
{
#if BEAM_TEST
	Beams();
#endif
	Legs_UpdateKickTimer( gEngfuncs.GetClientTime() );
	UpdateFirstPersonBody();
	UpdateFirstPersonShadow();
	UpdateFirstPersonKick();

	// Add in any game specific objects
	Game_AddObjects();

	GetClientVoiceMgr()->CreateEntities();
}

/*
=========================
HUD_StudioEvent

The entity's studio model description indicated an event was
fired during this frame, handle the event by it's tag ( e.g., muzzleflash, sound )
=========================
*/
void DLLEXPORT HUD_StudioEvent( const struct mstudioevent_s *event, const struct cl_entity_s *entity )
{
	switch( event->event )
	{
	case 5001:
		gEngfuncs.pEfxAPI->R_MuzzleFlash( (float *)&entity->attachment[0], atoi( event->options ) );
		break;
	case 5011:
		gEngfuncs.pEfxAPI->R_MuzzleFlash( (float *)&entity->attachment[1], atoi( event->options ) );
		break;
	case 5021:
		gEngfuncs.pEfxAPI->R_MuzzleFlash( (float *)&entity->attachment[2], atoi( event->options ) );
		break;
	case 5031:
		gEngfuncs.pEfxAPI->R_MuzzleFlash( (float *)&entity->attachment[3], atoi( event->options ) );
		break;
	case 5002:
		gEngfuncs.pEfxAPI->R_SparkEffect( (float *)&entity->attachment[0], atoi( event->options ), -100, 100 );
		break;
	// Client side sound
	case 5004:		
		gEngfuncs.pfnPlaySoundByNameAtLocation( (char *)event->options, 1.0, (float *)&entity->attachment[0] );
		break;
	default:
		break;
	}
}

/*
=================
CL_UpdateTEnts

Simulation and cleanup of temporary entities
=================
*/
void DLLEXPORT HUD_TempEntUpdate (
	double frametime,   // Simulation time
	double client_time, // Absolute time on client
	double cl_gravity,  // True gravity on client
	TEMPENTITY **ppTempEntFree,   // List of freed temporary ents
	TEMPENTITY **ppTempEntActive, // List 
	int		( *Callback_AddVisibleEntity )( cl_entity_t *pEntity ),
	void	( *Callback_TempEntPlaySound )( TEMPENTITY *pTemp, float damp ) )
{
	static int gTempEntFrame = 0;
	int			i;
	TEMPENTITY	*pTemp, *pnext, *pprev;
	float		gravity, gravitySlow, life, fastFreq;

	// Nothing to simulate
	if( !*ppTempEntActive )	
		return;

	gEngfuncs.pEventAPI->EV_SetUpPlayerPrediction( false, true );

	// Store off the old count
	gEngfuncs.pEventAPI->EV_PushPMStates();

	// Now add in all of the players.
	gEngfuncs.pEventAPI->EV_SetSolidPlayers( -1 );

	// !!!BUGBUG	-- This needs to be time based
	gTempEntFrame = ( gTempEntFrame + 1 ) & 31;

	pTemp = *ppTempEntActive;

	// !!! Don't simulate while paused....  This is sort of a hack, revisit.
	if( frametime <= 0 )
	{
		while( pTemp )
		{
			if( !( pTemp->flags & FTENT_NOMODEL ) )
			{
				Callback_AddVisibleEntity( &pTemp->entity );
			}
			pTemp = pTemp->next;
		}
		goto finish;
	}

	pprev = NULL;
	fastFreq = client_time * 5.5;
	gravity = -frametime * cl_gravity;
	gravitySlow = gravity * 0.5f;

	while( pTemp )
	{
		int active;

		active = 1;

		life = pTemp->die - (float)client_time;
		pnext = pTemp->next;
		if( life < 0 )
		{
			if( pTemp->flags & FTENT_FADEOUT )
			{
				if( pTemp->entity.curstate.rendermode == kRenderNormal)
					pTemp->entity.curstate.rendermode = kRenderTransTexture;
				pTemp->entity.curstate.renderamt = pTemp->entity.baseline.renderamt * ( 1 + life * pTemp->fadeSpeed );
				if( pTemp->entity.curstate.renderamt <= 0 )
					active = 0;
			}
			else 
				active = 0;
		}
		if( !active )		// Kill it
		{
			pTemp->next = *ppTempEntFree;
			*ppTempEntFree = pTemp;
			if( !pprev )	// Deleting at head of list
				*ppTempEntActive = pnext;
			else
				pprev->next = pnext;
		}
		else
		{
			pprev = pTemp;

			VectorCopy( pTemp->entity.origin, pTemp->entity.prevstate.origin );

			if( pTemp->flags & FTENT_SPARKSHOWER )
			{
				// Adjust speed if it's time
				// Scale is next think time
				if( client_time > pTemp->entity.baseline.scale )
				{
					// Show Sparks
					gEngfuncs.pEfxAPI->R_SparkEffect( pTemp->entity.origin, 8, -200, 200 );

					// Reduce life
					pTemp->entity.baseline.framerate -= 0.1f;

					if( pTemp->entity.baseline.framerate <= 0.0f )
					{
						pTemp->die = client_time;
					}
					else
					{
						// So it will die no matter what
						pTemp->die = client_time + 0.5;

						// Next think
						pTemp->entity.baseline.scale = client_time + 0.1;
					}
				}
			}
			else if( pTemp->flags & FTENT_PLYRATTACHMENT )
			{
				cl_entity_t *pClient;

				pClient = gEngfuncs.GetEntityByIndex( pTemp->clientIndex );

				VectorAdd( pClient->origin, pTemp->tentOffset, pTemp->entity.origin );
			}
			else if( pTemp->flags & FTENT_SINEWAVE )
			{
				pTemp->x += pTemp->entity.baseline.origin[0] * (float)frametime;
				pTemp->y += pTemp->entity.baseline.origin[1] * (float)frametime;

				pTemp->entity.origin[0] = pTemp->x + sin( pTemp->entity.baseline.origin[2] + client_time * pTemp->entity.prevstate.frame ) * ( 10 * pTemp->entity.curstate.framerate );
				pTemp->entity.origin[1] = pTemp->y + sin( pTemp->entity.baseline.origin[2] + fastFreq + 0.7f ) * ( 8 * pTemp->entity.curstate.framerate );
				pTemp->entity.origin[2] += pTemp->entity.baseline.origin[2] * frametime;
			}
			else if( pTemp->flags & FTENT_SPIRAL )
			{
				pTemp->entity.origin[0] += pTemp->entity.baseline.origin[0] * (float)frametime + 8 * sin( client_time * 20 + (size_t)pTemp );
				pTemp->entity.origin[1] += pTemp->entity.baseline.origin[1] * (float)frametime + 4 * sin( client_time * 30 + (size_t)pTemp );
				pTemp->entity.origin[2] += pTemp->entity.baseline.origin[2] * (float)frametime;
			}
			else 
			{
				for( i = 0; i < 3; i++ )
					pTemp->entity.origin[i] += pTemp->entity.baseline.origin[i] * (float)frametime;
			}
			
			if( pTemp->flags & FTENT_SPRANIMATE )
			{
				pTemp->entity.curstate.frame += (float)frametime * pTemp->entity.curstate.framerate;
				if( pTemp->entity.curstate.frame >= pTemp->frameMax )
				{
					pTemp->entity.curstate.frame = pTemp->entity.curstate.frame - (int)( pTemp->entity.curstate.frame );

					if( !( pTemp->flags & FTENT_SPRANIMATELOOP ) )
					{
						// this animating sprite isn't set to loop, so destroy it.
						pTemp->die = client_time;
						pTemp = pnext;
						continue;
					}
				}
			}
			else if( pTemp->flags & FTENT_SPRCYCLE )
			{
				pTemp->entity.curstate.frame += frametime * 10;
				if( pTemp->entity.curstate.frame >= pTemp->frameMax )
				{
					pTemp->entity.curstate.frame = pTemp->entity.curstate.frame - (int)( pTemp->entity.curstate.frame );
				}
			}

			if( pTemp->flags & FTENT_ROTATE )
			{
				pTemp->entity.angles[0] += pTemp->entity.baseline.angles[0] * (float)frametime;
				pTemp->entity.angles[1] += pTemp->entity.baseline.angles[1] * (float)frametime;
				pTemp->entity.angles[2] += pTemp->entity.baseline.angles[2] * (float)frametime;

				VectorCopy( pTemp->entity.angles, pTemp->entity.latched.prevangles );
			}

			if( pTemp->flags & ( FTENT_COLLIDEALL | FTENT_COLLIDEWORLD ) )
			{
				vec3_t	traceNormal( 0.0f, 0.0f, 0.0f );
				float	traceFraction = 1;

				if( pTemp->flags & FTENT_COLLIDEALL )
				{
					pmtrace_t pmtrace;
					physent_t *pe;

					gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );

					gEngfuncs.pEventAPI->EV_PlayerTrace( pTemp->entity.prevstate.origin, pTemp->entity.origin, PM_STUDIO_BOX, -1, &pmtrace );

					if( pmtrace.fraction != 1 )
					{
						pe = gEngfuncs.pEventAPI->EV_GetPhysent( pmtrace.ent );

						if( !pmtrace.ent || ( pe->info != pTemp->clientIndex ) )
						{
							traceFraction = pmtrace.fraction;
							VectorCopy( pmtrace.plane.normal, traceNormal );

							if( pTemp->hitcallback )
							{
								(*pTemp->hitcallback)( pTemp, &pmtrace );
							}
						}
					}
				}
				else if( pTemp->flags & FTENT_COLLIDEWORLD )
				{
					pmtrace_t pmtrace;

					gEngfuncs.pEventAPI->EV_SetTraceHull( 2 );

					gEngfuncs.pEventAPI->EV_PlayerTrace( pTemp->entity.prevstate.origin, pTemp->entity.origin, PM_STUDIO_BOX | PM_WORLD_ONLY, -1, &pmtrace );

					if( pmtrace.fraction != 1 )
					{
						traceFraction = pmtrace.fraction;
						VectorCopy( pmtrace.plane.normal, traceNormal );

						if( pTemp->flags & FTENT_SPARKSHOWER )
						{
							VectorScale( pTemp->entity.baseline.origin, 0.6f, pTemp->entity.baseline.origin );

							if( Length( pTemp->entity.baseline.origin ) < 10 )
							{
								pTemp->entity.baseline.framerate = 0.0;								
							}
						}

						if( pTemp->hitcallback )
						{
							(*pTemp->hitcallback)( pTemp, &pmtrace );
						}
					}
				}
				
				if( traceFraction != 1 )	// Decent collision now, and damping works
				{
					float  proj, damp;

					// Place at contact point
					VectorMA( pTemp->entity.prevstate.origin, traceFraction * (float)frametime, pTemp->entity.baseline.origin, pTemp->entity.origin );
					// Damp velocity
					damp = pTemp->bounceFactor;
					if( pTemp->flags & ( FTENT_GRAVITY | FTENT_SLOWGRAVITY ) )
					{
						damp *= 0.5f;
						if( traceNormal[2] > 0.9f )		// Hit floor?
						{
							if( pTemp->entity.baseline.origin[2] <= 0 && pTemp->entity.baseline.origin[2] >= gravity*3 )
							{
								damp = 0;		// Stop
								pTemp->flags &= ~( FTENT_ROTATE | FTENT_GRAVITY | FTENT_SLOWGRAVITY | FTENT_COLLIDEWORLD | FTENT_SMOKETRAIL);
								pTemp->entity.angles[0] = 0;
								pTemp->entity.angles[2] = 0;
							}
						}
					}

					if( pTemp->hitSound )
					{
						Callback_TempEntPlaySound( pTemp, damp );
					}

					if( pTemp->flags & FTENT_COLLIDEKILL )
					{
						// die on impact
						pTemp->flags &= ~FTENT_FADEOUT;	
						pTemp->die = client_time;			
					}
					else
					{
						// Reflect velocity
						if( damp != 0 )
						{
							proj = DotProduct( pTemp->entity.baseline.origin, traceNormal );
							VectorMA( pTemp->entity.baseline.origin, -proj * 2, traceNormal, pTemp->entity.baseline.origin );
							// Reflect rotation (fake)

							pTemp->entity.angles[1] = -pTemp->entity.angles[1];
						}
						
						if( damp != 1 )
						{
							VectorScale( pTemp->entity.baseline.origin, damp, pTemp->entity.baseline.origin );
							VectorScale( pTemp->entity.angles, 0.9, pTemp->entity.angles );
						}
					}
				}
			}

			if( ( pTemp->flags & FTENT_FLICKER ) && gTempEntFrame == pTemp->entity.curstate.effects )
			{
				dlight_t *dl = gEngfuncs.pEfxAPI->CL_AllocDlight(0);
				VectorCopy( pTemp->entity.origin, dl->origin );
				dl->radius = 60;
				dl->color.r = 255;
				dl->color.g = 120;
				dl->color.b = 0;
				dl->die = client_time + 0.01;
			}

			if( pTemp->flags & FTENT_SMOKETRAIL )
			{
				gEngfuncs.pEfxAPI->R_RocketTrail( pTemp->entity.prevstate.origin, pTemp->entity.origin, 1 );
			}

			if( pTemp->flags & FTENT_GRAVITY )
				pTemp->entity.baseline.origin[2] += gravity;
			else if( pTemp->flags & FTENT_SLOWGRAVITY )
				pTemp->entity.baseline.origin[2] += gravitySlow;

			if( pTemp->flags & FTENT_CLIENTCUSTOM )
			{
				if( pTemp->callback )
				{
					(*pTemp->callback)( pTemp, frametime, client_time );
				}
			}

			// Cull to PVS (not frustum cull, just PVS)
			if( !( pTemp->flags & FTENT_NOMODEL ) )
			{
				if( !Callback_AddVisibleEntity( &pTemp->entity ) )
				{
					if( !( pTemp->flags & FTENT_PERSIST ) )
					{
						pTemp->die = client_time;			// If we can't draw it this frame, just dump it.
						pTemp->flags &= ~FTENT_FADEOUT;	// Don't fade out, just die
					}
				}
			}
		}
		pTemp = pnext;
	}
finish:
	// Restore state info
	gEngfuncs.pEventAPI->EV_PopPMStates();
}

/*
=================
HUD_GetUserEntity

If you specify negative numbers for beam start and end point entities, then
  the engine will call back into this function requesting a pointer to a cl_entity_t 
  object that describes the entity to attach the beam onto.

Indices must start at 1, not zero.
=================
*/
cl_entity_t DLLEXPORT *HUD_GetUserEntity( int index )
{
#if BEAM_TEST
	// None by default, you would return a valic pointer if you create a client side
	//  beam and attach it to a client side entity.
	if( index > 0 && index <= 1 )
	{
		return &beams[index];
	}
	else
	{
		return NULL;
	}
#else
	return NULL;
#endif
}