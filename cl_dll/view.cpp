//========= Copyright (c) 1996-2002, Valve LLC, All rights reserved. ============//
//
// Purpose: View/refresh setup functions (Custom BF3 / HL2 Feel + Iron Sight)
//
//=============================================================================

#include "hud.h"
#include "cl_util.h"
#include "cvardef.h"
#include "usercmd.h"
#include "const.h"

#include "entity_state.h"
#include "cl_entity.h"
#include "ref_params.h"
#include "in_defs.h"
#include "pm_movevars.h"
#include "pm_shared.h"
#include "pm_defs.h"
#include "event_api.h"
#include "pmtrace.h"
#include "screenfade.h"
#include "shake.h"
#include "hltv.h"
#include "view.h"

extern "C" {
	float vecNewViewAngles[3];
	int iHasNewViewAngles;
	float vecNewViewOrigin[3];
	int iHasNewViewOrigin;
	int iIsSpectator;
}

extern "C" {
	int CL_IsThirdPerson( void );
	void CL_CameraOffset( float *ofs );
	void DLLEXPORT V_CalcRefdef( struct ref_params_s *pparams );
	void PM_ParticleLine( float *start, float *end, int pcolor, float life, float vert );
	int PM_GetVisEntInfo( int ent );
	int PM_GetPhysEntInfo( int ent );
	void InterpolateAngles( float * start, float * end, float * output, float frac );
	void NormalizeAngles( float * angles );
	float Distance( const float * v1, const float * v2 );
	float AngleBetweenVectors( const float * v1, const float * v2 );
	float vJumpOrigin[3];
	float vJumpAngles[3];
}

void V_DropPunchAngle( float frametime, float *ev_punchangle );
void VectorAngles( const float *forward, float *angles );

extern void Legs_TriggerKick( int iMode );
extern void Legs_TriggerSlide( float flDuration );
static void Cmd_LegsSlide( void )
{
	float flDur = 0.90f;
	if( gEngfuncs.Cmd_Argc() >= 2 )
	{
		float v = (float)atof( gEngfuncs.Cmd_Argv( 1 ) );
		if( v > 0.1f && v < 5.0f )
			flDur = v;
	}
	Legs_TriggerSlide( flDur );
}
static bool s_bDanceClientActive = false;
static bool s_bDanceForcedTP = false;
static void Cmd_DanceState( void )
{
	int iOn = 0;
	if( gEngfuncs.Cmd_Argc() >= 2 && gEngfuncs.Cmd_Argv( 1 )[0] == '1' )
		iOn = 1;
	if( iOn )
	{
		if( !s_bDanceClientActive )
		{
			if( !CL_IsThirdPerson() )
			{
				s_bDanceForcedTP = true;
				gEngfuncs.pfnClientCmd( "thirdperson\n" );
			}
			else
			{
				s_bDanceForcedTP = false;
			}
			s_bDanceClientActive = true;
		}
	}
	else
	{
		if( s_bDanceClientActive )
		{
			s_bDanceClientActive = false;
			if( s_bDanceForcedTP )
			{
				s_bDanceForcedTP = false;
				gEngfuncs.pfnClientCmd( "firstperson\n" );
			}
		}
	}
}
static void Cmd_LegsKick( void )
{
	int iMode = 0;
	if( gEngfuncs.Cmd_Argc() >= 2 )
	{
		const char *psz = gEngfuncs.Cmd_Argv( 1 );
		if( psz[0] == '2' )
			iMode = 2;
		else if( psz[0] == '1' )
			iMode = 1;
	}
	Legs_TriggerKick( iMode );
}

static int   s_iGlockSilenced = 0;
static float s_flGlockSilencerBusyUntil = 0.0f;

extern "C" int CL_IsGlockSilenced( void )
{
	return s_iGlockSilenced;
}

extern "C" int CL_IsGlockSilencerBusy( void )
{
	float flNow = gEngfuncs.GetClientTime();
	if( flNow < s_flGlockSilencerBusyUntil - 10.0f )
		s_flGlockSilencerBusyUntil = 0.0f;
	return ( flNow < s_flGlockSilencerBusyUntil ) ? 1 : 0;
}

static void Cmd_GlockSilencer( void )
{
	if( gEngfuncs.Cmd_Argc() >= 2 )
	{
		const char *psz = gEngfuncs.Cmd_Argv( 1 );
		s_iGlockSilenced = ( psz[0] == '1' ) ? 1 : 0;
	}
}

static void Cmd_GlockSilencerBusy( void )
{
	if( gEngfuncs.Cmd_Argc() >= 2 )
	{
		float flDur = (float)atof( gEngfuncs.Cmd_Argv( 1 ) );
		s_flGlockSilencerBusyUntil = ( flDur > 0.0f ) ? ( gEngfuncs.GetClientTime() + flDur ) : 0.0f;
	}
}

#include "r_studioint.h"
#include "com_model.h"
#include "studio.h"

extern engine_studio_api_t IEngineStudio;

extern cvar_t	*cl_forwardspeed;
extern cvar_t	*chase_active;
extern cvar_t	*scr_ofsx, *scr_ofsy, *scr_ofsz;
extern cvar_t	*cl_vsmoothing;
extern cvar_t	*cl_viewbob;
extern Vector   dead_viewangles;

// === VARIABLES COMPARTIDAS CON cl_dll/health.h / health.cpp ===
extern int g_iPlayerWaterLevel;
extern int g_bRespawnBarsActive;
extern int g_bDrownAnimActive;

// === CAMARA DE MUERTE Y RESPAWN (tercera persona) ===
extern int g_bDeathCam;   // definido en in_camera.cpp
void V_GetChaseOrigin( float * angles, float * origin, float distance, float * returnvec );

cvar_t *cl_deathcam;        // 1 = activar camara de muerte en tercera persona
cvar_t *cl_deathcam_dist;   // distancia final de la camara
cvar_t *cl_deathcam_pitch;  // inclinacion (grados, positivo = mira hacia abajo)
cvar_t *cl_deathcam_speed;  // velocidad de giro lento alrededor del cuerpo (grados/seg)
cvar_t *cl_deathcam_side;   // angulo inicial respecto a hacia donde miraba (180 = de frente)

static bool  g_bRespawnCamActive    = false;
static bool  g_bRespawnCamPending   = false;
static float g_flRespawnCamStart    = 0.0f;
static float g_flRespawnCamDuration = 5.00f;
static bool  g_bRespawnTurnPlayed   = false;
static bool  g_bRespawnZoomPlayed   = false;
static bool  g_bDiedPendingRespawn  = false;

// === GIRO RAPIDO 180° ESTILO CS:GO / PS3 ===
static cvar_t *cl_spin180_time      = NULL;
static bool    g_bSpin180Active     = false;
static float   g_flSpin180Start     = -1.0f;
static float   g_flSpin180LastOffset = 0.0f;

static bool V_IsTrainIntroMap( void )
{
	const char *pszLevel = gEngfuncs.pfnGetLevelName();
	if ( !pszLevel || !pszLevel[0] )
		return false;

	char szLower[256];
	int i = 0;
	for ( ; pszLevel[i] && i < (int)sizeof( szLower ) - 1; i++ )
	{
		char c = pszLevel[i];
		if ( c >= 'A' && c <= 'Z' )
			c += 'a' - 'A';
		szLower[i] = c;
	}
	szLower[i] = 0;
	return ( strstr( szLower, "c0a0" ) != NULL );
}

void Cmd_RespawnCam( void )
{
	float flDur = 5.00f;
	if ( gEngfuncs.Cmd_Argc() > 1 )
	{
		float flArg = (float)atof( gEngfuncs.Cmd_Argv( 1 ) );
		if ( flArg > 0.5f )
			flDur = flArg;
	}

	g_bDiedPendingRespawn  = false;
	g_bRespawnCamActive    = false;
	g_bRespawnCamPending   = true;
	g_flRespawnCamDuration = flDur;
	g_bRespawnTurnPlayed   = false;
	g_bRespawnZoomPlayed   = false;
}

#define	CAM_MODE_RELAX		1
#define CAM_MODE_FOCUS		2

vec3_t v_origin, v_angles, v_cl_angles, v_sim_org, v_lastAngles;
float v_frametime, v_lastDistance;	
float v_cameraRelaxAngle = 5.0f;
float v_cameraFocusAngle = 35.0f;
int v_cameraMode = CAM_MODE_FOCUS;
qboolean v_resetCamera = 1;

vec3_t v_client_aimangles;
vec3_t g_ev_punchangle;

cvar_t	*scr_ofsx;
cvar_t	*scr_ofsy;
cvar_t	*scr_ofsz;

cvar_t	*v_centermove;
cvar_t	*v_centerspeed;

cvar_t	*cl_bobcycle;
cvar_t	*cl_bob;
cvar_t	*cl_bobup;
cvar_t	*cl_waterdist;
cvar_t	*cl_chasedist;

cvar_t *cl_rollangles;
cvar_t *cl_rollspeed;
cvar_t *cl_tiltextra;
cvar_t *cl_jumpweight;

// === NUEVOS COMANDOS (CVARS) PARA AJUSTAR EN CONSOLA ===
cvar_t *cl_weapon_lag;      // Retraso del arma al girar camara (def: 1.0)
cvar_t *cl_weapon_lag_pitch; // Cuanto se desplaza el arma segun mires arriba/abajo (def: 0.5, HL2 original = 1.0)
cvar_t *cl_weapon_strafe;   // Inclinacion del arma al moverse de lado (def: 1.0)
cvar_t *cl_weapon_jump;     // Peso del arma y camara al saltar/caer (def: 1.0)
cvar_t *cl_weapon_walkbob;  // Vaiven en arco al caminar/correr estilo BF3/GMod (def: 1.0)
cvar_t *cl_cam_tilt;        // Movimiento sutil de camara del jugador al caminar/strafe (def: 1.0)

// === SISTEMA DE APUNTADO (IRON SIGHT) Y SUPERCORRER ===
cvar_t *cl_ironsight_fov;
cvar_t *cl_sprint_fov;
cvar_t *cl_ironsight_speed;
cvar_t *cl_ironsight_x;
cvar_t *cl_ironsight_y;
cvar_t *cl_ironsight_z;
cvar_t *cl_tpaim;            // 1 = camara sobre el hombro (estilo GTA V) en tercera persona con armas
cvar_t *cl_tpaim_dist;       // distancia de la camara al apuntar (def: 55)
cvar_t *cl_tpaim_x;          // desplazamiento lateral (derecha +, izquierda -) (def: 18)
cvar_t *cl_tpaim_z;          // altura extra de la camara (def: 4)
cvar_t *cl_ironsight_calm;   // fraccion de roll/tilt de camara que queda al apuntar (0 = nada, 1 = todo)
cvar_t *cl_ironsight_keep;   // 1 = sigue apuntando al cambiar entre armas con mira

static bool g_bAiming = false;
static bool g_bSprinting = false;
static float g_flCurrentFOV = 100.0f;
static float g_flAimBlend = 0.0f;
static bool g_bContraCancelLockPending = false;
static float g_flContraCancelLockUntil = 0.0f;
static bool g_bContraForceSeq = false;
static bool g_bCustomViewAnimActive = false;

// Camara sobre el hombro: lo lee in_camera.cpp (CL_CameraOffset)
float g_flTPAimBlend = 0.0f;
float g_flTPAimDist  = 55.0f;
static bool g_bTPAimOn = false;
static float g_flTPShoulderSignTarget = 1.0f; // 1 = hombro derecho, -1 = hombro izquierdo
static float g_flTPShoulderSign       = 1.0f;
static char g_szAimModel[128] = "";

// Unico lugar donde cambia el estado de apuntado. Avisa al cfg mediante alias
// (_mira_ui_on/_mira_ui_off para botones y sonidos, _mira_fov_in/_mira_fov_out para el zoom)
// para que los botones tactiles nunca queden desincronizados.
static void V_SetAiming( bool on, bool bFov )
{
	if ( g_bAiming == on )
		return;

	g_bAiming = on;
	if ( on )
	{
		gEngfuncs.pfnServerCmd( "_sv_aim 1\n" );
		gEngfuncs.pfnClientCmd( "_mira_ui_on\n" );
		if ( bFov )
			gEngfuncs.pfnClientCmd( "_mira_fov_in\n" );
	}
	else
	{
		gEngfuncs.pfnServerCmd( "_sv_aim 0\n" );
		gEngfuncs.pfnClientCmd( "_mira_ui_off\n" );
		if ( bFov )
			gEngfuncs.pfnClientCmd( "_mira_fov_out\n" );
	}
}

// Devuelve el nombre del viewmodel en minusculas (o false si aun no hay modelo)
static bool V_GetViewModelNameLower( cl_entity_t *view, char *out, int outsize )
{
	if ( !view || !view->model || !view->model->name[0] )
		return false;

	int i = 0;
	for ( ; view->model->name[i] && i < outsize - 1; i++ )
	{
		char c = view->model->name[i];
		if ( c >= 'A' && c <= 'Z' )
			c += 'a' - 'A';
		out[i] = c;
	}
	out[i] = 0;
	return true;
}

bool V_GetWeaponIronSightOffset( cl_entity_t *view, vec3_t &outOffset, vec3_t &outAngles )
{
	outOffset = vec3_t( 0, 0, 0 );
	outAngles = vec3_t( 0, 0, 0 );

	char name[128];
	if ( !V_GetViewModelNameLower( view, name, sizeof( name ) ) )
		return false;

	// Ignora palanca, granadas y armas sin mira
	if ( strstr( name, "crowbar" ) || strstr( name, "grenade" ) ||
	     strstr( name, "satchel" ) || strstr( name, "tripmine" ) ||
	     strstr( name, "squeak" )  || strstr( name, "egon" ) ||
	     strstr( name, "hgun" ) ||
	     strstr( name, "rpg" ) )
		return false;

	if ( strstr( name, "9mmar" ) ) // MP5
	{
		outOffset = vec3_t( 2.0f, -2.55f, 2.85f );
		outAngles = vec3_t( 0.0f, 0.2f, 0.0f );
		return true;
	}
	else if ( strstr( name, "9mmhandgun" ) ) // Glock
	{
		outOffset = vec3_t( 1.5f, -4.35f, 5.65f );
		outAngles = vec3_t( 0.2f, -0.1f, 0.0f );
		return true;
	}
	else if ( strstr( name, "shotgun" ) ) // Escopeta
	{
		outOffset = vec3_t( 2.0f, -5.2f, 4.85f );
		outAngles = vec3_t( 0.3f, 0.0f, 0.0f );
		return true;
	}
	else if ( strstr( name, "357" ) ) // Revolver
	{
		outOffset = vec3_t( 2.5f, -6.15f, 4.65f );
		return true;
	}
	else if ( strstr( name, "gauss" ) ) // Gauss
	{
		outOffset = vec3_t( 0.0f, -3.5f, 2.7f );
		return true;
	}
	else if ( strstr( name, "crossbow" ) ) // Ballesta / Sniper
	{
		outOffset = vec3_t( 0.0f, -8.3f, 5.2f );
		return true;
	}

	return false;
}

void Cmd_MiraToggle( void )
{
	cl_entity_t *view = gEngfuncs.GetViewModel();
	vec3_t dummyOff, dummyAng;
	bool bCan = V_GetWeaponIronSightOffset( view, dummyOff, dummyAng );

	// DIAGNOSTICO: mira la consola al pulsar el boton de mira
	gEngfuncs.Con_Printf( "[mira] viewmodel='%s' puede_apuntar=%d apuntando_antes=%d\n",
		( view && view->model ) ? view->model->name : "(NULL)", bCan ? 1 : 0, g_bAiming ? 1 : 0 );

	if ( !g_bAiming && !bCan )
		return;

	if ( g_bAiming )
	{
		V_SetAiming( false, true );
		return;
	}

	if ( g_bSprinting )
	{
		g_bSprinting = false;
		gEngfuncs.pfnClientCmd( "-supercorrer\n" );
		gEngfuncs.pfnServerCmd( "_sv_sprint 0\n" );
	}

	// Recuerda con que arma empezaste a apuntar (para salir de la mira si la cambias)
	char szName[128];
	if ( V_GetViewModelNameLower( view, szName, sizeof( szName ) ) )
	{
		strncpy( g_szAimModel, szName, sizeof( g_szAimModel ) - 1 );
		g_szAimModel[sizeof( g_szAimModel ) - 1] = 0;
	}

	V_SetAiming( true, true );
}

// Comandos internos para sincronizar con +supercorrer y -supercorrer
void Cmd_SprintStart( void )
{
	// Si estaba apuntando, cancela el apuntado para empezar a correr
	if ( g_bAiming )
	{
		V_SetAiming( false, false );
	}
	g_bSprinting = true;
	gEngfuncs.pfnServerCmd( "_sv_sprint 1\n" );
}

void Cmd_SprintStop( void )
{
	g_bSprinting = false;
	gEngfuncs.pfnServerCmd( "_sv_sprint 0\n" );
}

void Cmd_ContraCancelAim( void )
{
	g_bContraCancelLockPending = true;
	g_bContraForceSeq = true;
	if ( g_bAiming )
		V_SetAiming( false, true );
}

void Cmd_TPShoulderSwap( void )
{
	if ( !CL_IsThirdPerson() || !g_bTPAimOn )
		return;
	g_flTPShoulderSignTarget = ( g_flTPShoulderSignTarget > 0.0f ) ? -1.0f : 1.0f;
}

void Cmd_Spin180( void )
{
	if ( g_bSpin180Active || g_bRespawnCamActive || g_bDrownAnimActive || gEngfuncs.IsSpectateOnly() )
		return;
	g_bSpin180Active = true;
	g_flSpin180Start = -1.0f;
	g_flSpin180LastOffset = 0.0f;
}

void Cmd_Spin180Up( void )
{
	// No hace nada al soltar si tu boton usa +spin180
}

extern "C" int CL_IsSuperSprinting( void )
{
	return g_bSprinting ? 1 : 0;
}

extern "C" float CL_GetCrowbarSeqDuration( int iSeq, float flFallback )
{
	cl_entity_t *view = gEngfuncs.GetViewModel();
	if ( !view || !view->model )
		return flFallback;
	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( view->model );
	if ( pstudiohdr && iSeq >= 0 && iSeq < pstudiohdr->numseq )
	{
		mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)pstudiohdr + pstudiohdr->seqindex) + iSeq;
		if ( pseqdesc->fps > 0.0f && pseqdesc->numframes > 1 )
			return (float)( pseqdesc->numframes - 1 ) / pseqdesc->fps;
	}
	return flFallback;
}

// === HELPERS DE SECUENCIAS (PORTABLES: GCC, CLANG, MSVC) ===
static bool V_StrEqI( const char *a, const char *b )
{
	if ( !a || !b )
		return false;
	while ( *a && *b )
	{
		char ca = *a++;
		char cb = *b++;
		if ( ca >= 'A' && ca <= 'Z' ) ca += 'a' - 'A';
		if ( cb >= 'A' && cb <= 'Z' ) cb += 'a' - 'A';
		if ( ca != cb )
			return false;
	}
	return ( *a == 0 && *b == 0 );
}

static bool V_ContainsI( const char *szText, const char *szSub )
{
	if ( !szText || !szSub || !szSub[0] )
		return false;
	for ( int i = 0; szText[i]; i++ )
	{
		int j = 0;
		while ( szText[i + j] && szSub[j] )
		{
			char a = szText[i + j];
			char b = szSub[j];
			if ( a >= 'A' && a <= 'Z' ) a += 'a' - 'A';
			if ( b >= 'A' && b <= 'Z' ) b += 'a' - 'A';
			if ( a != b )
				break;
			j++;
		}
		if ( !szSub[j] )
			return true;
	}
	return false;
}

static int V_FindSeqByName( studiohdr_t *pstudiohdr, const char *pszName )
{
	if ( !pstudiohdr || pstudiohdr->numseq <= 0 || !pszName || !pszName[0] )
		return -1;
	mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex );
	for ( int i = 0; i < pstudiohdr->numseq; i++ )
	{
		if ( V_StrEqI( pseq[i].label, pszName ) )
			return i;
	}
	return -1;
}

static float V_GetSeqDuration( studiohdr_t *pstudiohdr, int iSeq, float flFallback )
{
	if ( !pstudiohdr || iSeq < 0 || iSeq >= pstudiohdr->numseq )
		return flFallback;
	mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex ) + iSeq;
	if ( pseq->fps > 0.0f && pseq->numframes > 1 )
		return (float)( pseq->numframes - 1 ) / pseq->fps;
	return flFallback;
}

// Duracion util de reproduccion: corta ~2 frames antes de (numframes - 1)
// para evitar el frame extra en el cambio de animacion (especialmente a 30-60 FPS).
static float V_GetSeqPlayDuration( studiohdr_t *pstudiohdr, int iSeq, float flFallback )
{
	if ( !pstudiohdr || iSeq < 0 || iSeq >= pstudiohdr->numseq )
		return flFallback;
	mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex ) + iSeq;
	if ( pseq->fps > 0.0f && pseq->numframes > 1 )
	{
		float flFrame = 1.0f / pseq->fps;
		float flMargin = ( flFrame * 2.0f > 0.055f ) ? ( flFrame * 2.0f ) : 0.055f;
		float flDur = (float)( pseq->numframes - 1 ) / pseq->fps - flMargin;
		return ( flDur > 0.04f ) ? flDur : 0.04f;
	}
	return flFallback;
}

// Overrides manuales en SEGUNDOS exactos para runstart y runend por arma.
// Deja 0.0f para usar la duracion exacta automatica del .mdl.
static float V_GetRunSeqSeconds( const char *szVMName, bool bIsEnd, studiohdr_t *pstudiohdr, int iSeq, float flFallback )
{
	struct RunTimeOverride { const char *szSubstr; float flStartSec; float flEndSec; };
	static const RunTimeOverride kRunTimes[] = {
		{ "v_9mmhandgun", 0.0f, 0.0f },
		{ "v_357",        0.0f, 0.0f },
		{ "v_9mmar",      0.0f, 0.0f },
		{ "v_shotgun",    0.0f, 0.0f },
		{ "v_crossbow",   0.0f, 0.0f },
		{ "v_rpg",        0.0f, 0.0f },
		{ "v_gauss",      0.0f, 0.0f },
		{ "v_egon",       0.0f, 0.0f },
		{ "v_hgun",       0.0f, 0.0f },
	};
	if ( szVMName && szVMName[0] )
	{
		for ( int i = 0; i < (int)( sizeof( kRunTimes ) / sizeof( kRunTimes[0] ) ); i++ )
		{
			if ( strstr( szVMName, kRunTimes[i].szSubstr ) )
			{
				float flVal = bIsEnd ? kRunTimes[i].flEndSec : kRunTimes[i].flStartSec;
				if ( flVal > 0.0f )
					return flVal;
				break;
			}
		}
	}
	return V_GetSeqPlayDuration( pstudiohdr, iSeq, flFallback );
}

static void V_PlayViewAnim( cl_entity_t *view, int iSeq, float flTime )
{
	gEngfuncs.pfnWeaponAnim( iSeq, view->curstate.body );
	view->curstate.sequence = iSeq;
	view->curstate.frame = 0.0f;
	view->curstate.animtime = flTime;
	view->curstate.framerate = 1.0f;
}

static bool V_IsSeqLooping( studiohdr_t *pstudiohdr, int iSeq )
{
	if ( !pstudiohdr || iSeq < 0 || iSeq >= pstudiohdr->numseq )
		return false;
	mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex ) + iSeq;
	return ( pseq->flags & STUDIO_LOOPING ) != 0;
}

extern "C" int CL_IsCustomViewAnimActive( void )
{
	return ( g_bCustomViewAnimActive || g_bContraCancelLockPending || g_bContraForceSeq ) ? 1 : 0;
}

extern "C" int CL_IsIronSightAiming( void )
{
	return g_bAiming ? 1 : 0;
}

extern "C" int CL_FindViewModelSequence( const char *pszName )
{
	cl_entity_t *view = gEngfuncs.GetViewModel();
	if ( !view || !view->model || !pszName || !pszName[0] )
		return -1;
	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( view->model );
	return V_FindSeqByName( pstudiohdr, pszName );
}

extern "C" float CL_GetViewModelSeqDuration( int iSeq, float flFallback )
{
	cl_entity_t *view = gEngfuncs.GetViewModel();
	if ( !view || !view->model )
		return flFallback;
	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( view->model );
	return V_GetSeqPlayDuration( pstudiohdr, iSeq, flFallback );
}

// Controla:
// 1) Revolver (.357): ironsight (2 brazos loop) e ironsightfire al disparar apuntando
// 2) Animaciones de +supercorrer (runstart -> run1 -> runend) en todas las armas de fuego
//    (v_crowbar.mdl se omite porque dlls/crowbar.cpp ya maneja sus propias animaciones)
static void V_UpdateViewModelAnims( struct ref_params_s *pparams, cl_entity_t *view, const char *szVMName, bool bDrownCam, bool bDeathCam )
{
	static char  s_szLastModel[128] = "";
	static int   s_iRunState = 0;          // 0=normal, 1=runstart, 2=run1, 3=runend
	static float s_flRunStateEnd = 0.0f;
	static float s_flRunAnimStart = 0.0f;
	static float s_flLastTime = 0.0f;
	static bool  s_bAimFirePlaying = false;
	static float s_flAimFireEnd = 0.0f;
	static float s_flAimFireAnimTime = -1.0f;
	static int   s_iLastIdleSeq = 0;
	static int   s_iFireSeq = -1;
	static float s_flFireAnimTime = -1.0f;
	static float s_flFireEnd = 0.0f;
	static int   s_iAttack3BtnState = -1;
	static int   s_iSilencerBtnState = -1;

	if ( pparams->time < s_flLastTime - 0.1f )
	{
		s_szLastModel[0] = 0;
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_bAimFirePlaying = false;
		s_flAimFireEnd = 0.0f;
		s_flAimFireAnimTime = -1.0f;
		s_iLastIdleSeq = 0;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		s_flFireEnd = 0.0f;
		s_iAttack3BtnState = -1;
		s_iSilencerBtnState = -1;
		g_bContraCancelLockPending = false;
		g_flContraCancelLockUntil = 0.0f;
		g_bContraForceSeq = false;
		g_bCustomViewAnimActive = false;
	}
	s_flLastTime = pparams->time;

	if ( g_bContraCancelLockPending )
	{
		g_bContraCancelLockPending = false;
		g_flContraCancelLockUntil = pparams->time + 0.55f;
	}
	if ( pparams->time < g_flContraCancelLockUntil - 2.0f )
		g_flContraCancelLockUntil = 0.0f;

	if ( !view || !view->model || !szVMName || !szVMName[0] || bDrownCam || bDeathCam || pparams->health <= 0 )
	{
		g_bContraForceSeq = false;
		g_bCustomViewAnimActive = false;
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_bAimFirePlaying = false;
		s_flAimFireEnd = 0.0f;
		s_flAimFireAnimTime = -1.0f;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		s_flFireEnd = 0.0f;
		if ( s_iAttack3BtnState != 0 )
		{
			s_iAttack3BtnState = 0;
			gEngfuncs.pfnClientCmd( "touch_hide wpn_Sattack3\n" );
		}
		if ( s_iSilencerBtnState != 0 )
		{
			s_iSilencerBtnState = 0;
			gEngfuncs.pfnClientCmd( "_silencer_btn_hide\n" );
		}
		return;
	}

	// Boton de habilidad +attack3 (por ahora solo en la escopeta)
	int iWantAttack3 = ( strstr( szVMName, "shotgun" ) != NULL ) ? 1 : 0;
	if ( iWantAttack3 != s_iAttack3BtnState )
	{
		s_iAttack3BtnState = iWantAttack3;
		gEngfuncs.pfnClientCmd( iWantAttack3 ? "touch_show wpn_Sattack3\n" : "touch_hide wpn_Sattack3\n" );
	}

	// Boton del silenciador (solo con la pistola Glock, vivo y fuera de Game Over / espectador)
	int iWantSilencer = ( !g_bRespawnCamActive && !g_iUser1 && !pparams->spectator && !gEngfuncs.IsSpectateOnly() && strstr( szVMName, "9mmhandgun" ) != NULL ) ? 1 : 0;
	if ( iWantSilencer != s_iSilencerBtnState )
	{
		s_iSilencerBtnState = iWantSilencer;
		gEngfuncs.pfnClientCmd( iWantSilencer ? "_silencer_btn_show\n" : "_silencer_btn_hide\n" );
	}

	// La palanca se controla en dlls/crowbar.cpp (aqui tambien aseguramos la animacion de contraataque)
	if ( strstr( szVMName, "crowbar" ) )
	{
		g_flContraCancelLockUntil = 0.0f;
		g_bCustomViewAnimActive = false;
		if ( g_bContraForceSeq )
		{
			g_bContraForceSeq = false;
			if ( view->curstate.sequence != 9 )
				V_PlayViewAnim( view, 9, pparams->time );
		}
		s_szLastModel[0] = 0;
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_bAimFirePlaying = false;
		s_flAimFireEnd = 0.0f;
		s_flAimFireAnimTime = -1.0f;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		s_flFireEnd = 0.0f;
		return;
	}

	// Si se cancelo la mira por +contrattack, no sobrescribir la animacion de contraataque
	if ( pparams->time < g_flContraCancelLockUntil )
	{
		g_bCustomViewAnimActive = true;
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_bAimFirePlaying = false;
		s_flAimFireEnd = 0.0f;
		s_flAimFireAnimTime = -1.0f;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		s_flFireEnd = 0.0f;
		return;
	}
	g_bContraForceSeq = false;
	g_bCustomViewAnimActive = false;

	// La pistola (v_9mmhandgun.mdl) se controla en dlls/glock.cpp igual que crowbar.cpp
	if ( szVMName && strstr( szVMName, "9mmhandgun" ) != NULL )
	{
		view->curstate.body = s_iGlockSilenced ? 1 : 0;
		g_flContraCancelLockUntil = 0.0f;
		g_bCustomViewAnimActive = ( CL_IsGlockSilencerBusy() != 0 );
		s_szLastModel[0] = 0;
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_bAimFirePlaying = false;
		s_flAimFireEnd = 0.0f;
		s_flAimFireAnimTime = -1.0f;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		s_flFireEnd = 0.0f;
		return;
	}

	// Al cambiar de arma, deja correr su Deploy() limpio
	if ( strcmp( szVMName, s_szLastModel ) != 0 )
	{
		strncpy( s_szLastModel, szVMName, sizeof( s_szLastModel ) - 1 );
		s_szLastModel[sizeof( s_szLastModel ) - 1] = 0;
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_bAimFirePlaying = false;
		s_flAimFireEnd = 0.0f;
		s_flAimFireAnimTime = -1.0f;
		s_iLastIdleSeq = 0;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		s_flFireEnd = 0.0f;
		return;
	}

	studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( view->model );
	if ( !pstudiohdr || pstudiohdr->numseq <= 0 )
		return;

	int iCurSeq = view->curstate.sequence;
	if ( iCurSeq < 0 || iCurSeq >= pstudiohdr->numseq )
		return;

	mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( (byte *)pstudiohdr + pstudiohdr->seqindex );
	int iRunStart = V_FindSeqByName( pstudiohdr, "runstart" );
	int iRun1     = V_FindSeqByName( pstudiohdr, "run1" );
	int iRunEnd   = V_FindSeqByName( pstudiohdr, "runend" );

	bool bIsPython = ( strstr( szVMName, "357" ) != NULL );
	int iIronIdle = bIsPython ? V_FindSeqByName( pstudiohdr, "ironsight" ) : -1;
	int iIronFire = bIsPython ? V_FindSeqByName( pstudiohdr, "ironsightfire" ) : -1;

	const char *szLabel = pseq[iCurSeq].label;
	bool bCurIsIdle     = ( V_ContainsI( szLabel, "idle" ) || V_ContainsI( szLabel, "fidget" ) || V_ContainsI( szLabel, "deep" ) );
	bool bCurIsRun      = ( ( iRunStart >= 0 && iCurSeq == iRunStart ) ||
	                        ( iRun1     >= 0 && iCurSeq == iRun1 )     ||
	                        ( iRunEnd   >= 0 && iCurSeq == iRunEnd ) );
	bool bCurIsIronIdle = ( iIronIdle >= 0 && iCurSeq == iIronIdle );
	bool bCurIsIronFire = ( iIronFire >= 0 && iCurSeq == iIronFire );

	bool bCurIsProtected = ( V_ContainsI( szLabel, "reload" )   ||
	                         V_ContainsI( szLabel, "draw" )     ||
	                         V_ContainsI( szLabel, "deploy" )   ||
	                         V_ContainsI( szLabel, "holster" )  ||
	                         V_ContainsI( szLabel, "pump" )     ||
	                         V_ContainsI( szLabel, "spin" )     ||
	                         V_ContainsI( szLabel, "silencer" ) );
	bool bCurIsFire = ( !bCurIsProtected && (
	                    V_ContainsI( szLabel, "fire" )    ||
	                    V_ContainsI( szLabel, "shoot" )   ||
	                    V_ContainsI( szLabel, "launch" )  ||
	                    V_ContainsI( szLabel, "grenade" ) ) );

	if ( bCurIsIdle )
		s_iLastIdleSeq = iCurSeq;

	int iIdle1 = V_FindSeqByName( pstudiohdr, "idle1" );
	if ( iIdle1 < 0 ) iIdle1 = V_FindSeqByName( pstudiohdr, "idle" );
	if ( iIdle1 < 0 ) iIdle1 = V_FindSeqByName( pstudiohdr, "longidle" );
	int iSafeIdle = ( iIdle1 >= 0 ) ? iIdle1 : ( ( s_iLastIdleSeq >= 0 && s_iLastIdleSeq < pstudiohdr->numseq ) ? s_iLastIdleSeq : 0 );

	// --- 1. Revolver (.357): 2 brazos al apuntar (ironsight / ironsightfire) ---
	if ( bIsPython && iIronIdle >= 0 && ( g_bAiming || bCurIsIronFire ) )
		g_bCustomViewAnimActive = true;
	if ( bIsPython && iIronIdle >= 0 )
	{
		if ( bCurIsIronFire )
		{
			if ( !s_bAimFirePlaying || view->curstate.animtime != s_flAimFireAnimTime )
			{
				s_bAimFirePlaying = true;
				s_flAimFireAnimTime = view->curstate.animtime;
				s_flAimFireEnd = pparams->time + V_GetSeqPlayDuration( pstudiohdr, iIronFire, 0.55f );
			}
			s_iRunState = 0;
			s_flRunStateEnd = 0.0f;
			s_iFireSeq = -1;
			s_flFireAnimTime = -1.0f;
			if ( pparams->time >= s_flAimFireEnd )
			{
				s_bAimFirePlaying = false;
				s_flAimFireAnimTime = -1.0f;
				int iNext = g_bAiming ? iIronIdle : iSafeIdle;
				V_PlayViewAnim( view, iNext, pparams->time );
			}
			else
			{
				view->curstate.framerate = 1.0f;
			}
			return;
		}
		s_bAimFirePlaying = false;
		s_flAimFireAnimTime = -1.0f;

		if ( g_bAiming )
		{
			s_iRunState = 0;
			s_flRunStateEnd = 0.0f;
			s_iFireSeq = -1;
			s_flFireAnimTime = -1.0f;
			if ( bCurIsIdle || bCurIsRun )
				V_PlayViewAnim( view, iIronIdle, pparams->time );
			else
				view->curstate.framerate = 1.0f;
			return;
		}
		else if ( bCurIsIronIdle )
		{
			V_PlayViewAnim( view, iSafeIdle, pparams->time );
			iCurSeq = iSafeIdle;
			bCurIsIdle = true;
			bCurIsIronIdle = false;
		}
	}

	// --- 2. Animaciones de +supercorrer (runstart -> run1 -> runend) ---
	if ( iRun1 < 0 )
		return;

	bool bShouldRun = ( g_bSprinting && !g_bAiming && pparams->simvel.Length2D() > 180.0f );

	// No interrumpir recarga, draw, spinup, pump ni holster
	if ( !( bCurIsIdle || bCurIsRun || bCurIsIronIdle || bCurIsFire ) )
	{
		s_iRunState = 0;
		s_flRunStateEnd = 0.0f;
		s_flRunAnimStart = 0.0f;
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
		return;
	}

	// En disparos: deja acabar la animacion de tiro y enseguida retoma correr
	// (sin esperar los 3-15s de WeaponIdle() de HL1)
	if ( bCurIsFire )
	{
		if ( iCurSeq != s_iFireSeq || view->curstate.animtime != s_flFireAnimTime )
		{
			s_iFireSeq = iCurSeq;
			s_flFireAnimTime = view->curstate.animtime;
			s_flFireEnd = pparams->time + V_GetSeqDuration( pstudiohdr, iCurSeq, 0.35f );
			s_iRunState = 0;
			s_flRunStateEnd = 0.0f;
			return;
		}
		if ( pparams->time < s_flFireEnd || !bShouldRun )
		{
			s_iRunState = 0;
			s_flRunStateEnd = 0.0f;
			return;
		}
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
	}
	else
	{
		s_iFireSeq = -1;
		s_flFireAnimTime = -1.0f;
	}

	if ( bShouldRun )
	{
		if ( s_iRunState == 0 || s_iRunState == 3 )
		{
			if ( iRunStart >= 0 )
			{
				V_PlayViewAnim( view, iRunStart, pparams->time );
				s_iRunState = 1;
				s_flRunAnimStart = pparams->time;
				s_flRunStateEnd = pparams->time + V_GetRunSeqSeconds( szVMName, false, pstudiohdr, iRunStart, 0.35f );
			}
			else
			{
				V_PlayViewAnim( view, iRun1, pparams->time );
				s_iRunState = 2;
				s_flRunAnimStart = pparams->time;
				s_flRunStateEnd = pparams->time + V_GetSeqPlayDuration( pstudiohdr, iRun1, 0.40f );
			}
		}
		else if ( s_iRunState == 1 )
		{
			if ( pparams->time >= s_flRunStateEnd )
			{
				V_PlayViewAnim( view, iRun1, pparams->time );
				s_iRunState = 2;
				s_flRunAnimStart = pparams->time;
				s_flRunStateEnd = pparams->time + V_GetSeqPlayDuration( pstudiohdr, iRun1, 0.40f );
			}
			else if ( bCurIsIdle && iRunStart >= 0 )
			{
				// Mantiene runstart sin reiniciar ni parpadear si llego un idle del servidor
				view->curstate.sequence = iRunStart;
				view->curstate.animtime = s_flRunAnimStart;
			}
		}
		else if ( s_iRunState == 2 )
		{
			if ( bCurIsIdle || ( !V_IsSeqLooping( pstudiohdr, iRun1 ) && pparams->time >= s_flRunStateEnd ) )
			{
				V_PlayViewAnim( view, iRun1, pparams->time );
				s_flRunAnimStart = pparams->time;
				s_flRunStateEnd = pparams->time + V_GetSeqPlayDuration( pstudiohdr, iRun1, 0.40f );
			}
		}
		view->curstate.framerate = 1.0f;
	}
	else
	{
		if ( s_iRunState == 1 || s_iRunState == 2 )
		{
			if ( iRunEnd >= 0 )
			{
				V_PlayViewAnim( view, iRunEnd, pparams->time );
				s_iRunState = 3;
				s_flRunAnimStart = pparams->time;
				s_flRunStateEnd = pparams->time + V_GetRunSeqSeconds( szVMName, true, pstudiohdr, iRunEnd, 0.35f );
			}
			else
			{
				s_iRunState = 0;
				V_PlayViewAnim( view, iSafeIdle, pparams->time );
			}
		}
		else if ( s_iRunState == 3 )
		{
			if ( pparams->time >= s_flRunStateEnd )
			{
				s_iRunState = 0;
				V_PlayViewAnim( view, iSafeIdle, pparams->time );
			}
			else if ( bCurIsIdle && iRunEnd >= 0 )
			{
				// Evita que un idle del servidor interrumpa runend con 1 frame raro
				view->curstate.sequence = iRunEnd;
				view->curstate.animtime = s_flRunAnimStart;
			}
		}
		else if ( bCurIsRun )
		{
			V_PlayViewAnim( view, iSafeIdle, pparams->time );
		}
	}

	g_bCustomViewAnimActive = ( s_iRunState != 0 );
}

cvar_t	v_iyaw_cycle		= {"v_iyaw_cycle", "2", 0, 2};
cvar_t	v_iroll_cycle		= {"v_iroll_cycle", "0.5", 0, 0.5};
cvar_t	v_ipitch_cycle		= {"v_ipitch_cycle", "1", 0, 1};
cvar_t	v_iyaw_level		= {"v_iyaw_level", "0.3", 0, 0.3};
cvar_t	v_iroll_level		= {"v_iroll_level", "0.1", 0, 0.1};
cvar_t	v_ipitch_level		= {"v_ipitch_level", "0.3", 0, 0.3};

float	v_idlescale;

float V_CalcBob( struct ref_params_s *pparams )
{
	static double bobtime;
	static float bob;
	float cycle;
	static float lasttime;
	vec3_t	vel;
	

	if( pparams->onground == -1 ||
		 pparams->time == lasttime )
	{
		return bob;		
	}

	lasttime = pparams->time;

	bobtime += pparams->frametime;
	cycle = bobtime - (int)( bobtime / cl_bobcycle->value ) * cl_bobcycle->value;
	cycle /= cl_bobcycle->value;
	
	if( cycle < cl_bobup->value )
	{
		cycle = M_PI_F * cycle / cl_bobup->value;
	}
	else
	{
		cycle = M_PI_F + M_PI_F * ( cycle - cl_bobup->value )/( 1.0f - cl_bobup->value );
	}

	VectorCopy( pparams->simvel, vel );
	vel[2] = 0;

	bob = sqrt( vel[0] * vel[0] + vel[1] * vel[1] ) * cl_bob->value;
	bob = bob * 0.3f + bob * 0.7f * sin(cycle);
	bob = Q_min( bob, 4.0f );
	bob = Q_max( bob, -7.0f );
	return bob;
}

float V_CalcRoll( vec3_t angles, vec3_t velocity, float rollangle, float rollspeed )
{
	float sign;
	float side;
	float value;
	vec3_t forward, right, up;
	
	AngleVectors( angles, forward, right, up );
	
	side = DotProduct( velocity, right );
	sign = side < 0.0f ? -1.0f : 1.0f;
	side = fabs( side );
	
	value = rollangle;
	if( side < rollspeed )
	{
		side = side * value / rollspeed;
	}
	else
	{
		side = value;
	}
	return side * sign;
}

typedef struct pitchdrift_s
{
	float pitchvel;
	int nodrift;
	float driftmove;
	double laststop;
} pitchdrift_t;

static pitchdrift_t pd;

/*
V_CalcViewModelLag
Retraso suave del arma al girar la camara (estilo HL2) controlado por cl_weapon_lag
*/
void V_CalcViewModelLag( struct ref_params_s *pparams, vec3_t &origin, vec3_t &angles, const vec3_t &original_angles )
{
	float flLagScale = cl_weapon_lag ? cl_weapon_lag->value : 1.0f;
	if ( flLagScale <= 0.0f )
		return;

	// Al apuntar, el retraso baja suavemente a 0.05 para maxima precision
	flLagScale += ( 0.05f - flLagScale ) * g_flAimBlend;

	// HL2 usa un FOV de arma de 54; aqui el FOV es ~100, asi que el mismo desplazamiento se ve mas pequeno.
	// Este factor lo compensa un poco (sube o baja el efecto con cl_weapon_lag).
	const float flFovComp = 1.5f;

	static vec3_t m_vecLastFacing;
	static bool s_bLagInit = false;

	vec3_t forward, right, up;
	AngleVectors( original_angles, forward, right, up );
 
	// Primer frame, carga de mapa o pausa larga: sin tiron
	if ( !s_bLagInit || pparams->frametime > 0.25f )
	{
		VectorCopy( forward, m_vecLastFacing );
		s_bLagInit = true;
	}

	if ( pparams->frametime != 0.0f )
	{
		vec3_t vDifference;
		VectorSubtract( forward, m_vecLastFacing, vDifference );
 
		float flSpeed = 5.0f;
		float flDiff = Length( vDifference );
		if ( flDiff > 1.5f )
		{
			float flScale = flDiff / 1.5f;
			flSpeed *= flScale;
		}
 
		// Con pocos FPS el paso no puede pasarse de 1 (evita que el arma oscile)
		float flStep = Q_min( flSpeed * pparams->frametime, 1.0f );
		VectorMA( m_vecLastFacing, flStep, vDifference, m_vecLastFacing );
		VectorNormalize( m_vecLastFacing );
		// Half-Life 2 usa 5.0 (antes estaba en 2.5, la mitad)
		VectorMA( origin, -5.0f * flFovComp * flLagScale, vDifference, origin );
	}
 
	float pitch = original_angles[PITCH];
	if ( pitch > 180.0f )
		pitch -= 360.0f;
	else if ( pitch < -180.0f )
		pitch += 360.0f;
 
	// Desplazamiento por mirar arriba/abajo (en HL2 original vale 1.0; aqui 0.5 para que el arma
	// no se vaya hacia el centro al mirar abajo). Ajustable con cl_weapon_lag_pitch.
	float flPitchScale = cl_weapon_lag_pitch ? cl_weapon_lag_pitch->value : 0.5f;
	flPitchScale *= flLagScale;
	VectorMA( origin, -pitch * 0.035f * flPitchScale, forward, origin );
	VectorMA( origin, -pitch * 0.03f * flPitchScale, right, origin );
	VectorMA( origin, -pitch * 0.02f * flPitchScale, up, origin );
}

/*
==================
V_CalcGunAngle
==================
*/
void V_CalcGunAngle( struct ref_params_s *pparams )
{	
	cl_entity_t *viewent;
	
	viewent = gEngfuncs.GetViewModel();
	if( !viewent )
		return;

	viewent->angles[YAW] = pparams->viewangles[YAW] + pparams->crosshairangle[YAW];
	viewent->angles[PITCH] = -pparams->viewangles[PITCH] + pparams->crosshairangle[PITCH] * 0.25f;

	viewent->angles[ROLL] -= v_idlescale * sin( pparams->time * v_iroll_cycle.value ) * v_iroll_level.value;
	viewent->angles[PITCH] -= v_idlescale * sin( pparams->time * v_ipitch_cycle.value ) * ( v_ipitch_level.value * 0.5f );
	viewent->angles[YAW] -= v_idlescale * sin( pparams->time * v_iyaw_cycle.value ) * v_iyaw_level.value;

	if( !( cl_viewbob && cl_viewbob->value ))
	{
		VectorCopy( viewent->angles, viewent->curstate.angles );
		VectorCopy( viewent->angles, viewent->latched.prevangles );
	}

	// 1. Strafe simetrico con peso de cuerpo (corregido para que izquierda y derecha sean iguales)
	float flStrafeScale = ( cl_weapon_strafe ? cl_weapon_strafe->value : 1.0f ) * ( 1.0f - g_flAimBlend );
	static float flStrafeSmooth = 0.0f;
	float side = DotProduct( pparams->simvel, pparams->right );
	flStrafeSmooth += ( side - flStrafeSmooth ) * Q_min( pparams->frametime * 8.0f, 1.0f );

	viewent->angles[ROLL] -= flStrafeSmooth * 0.022f * flStrafeScale;
	viewent->angles[YAW]  += flStrafeSmooth * 0.014f * flStrafeScale;

	// 2. Tu efecto favorito intacto: Peso en el aire, salto y golpe seco al aterrizar (BF3)
	float flJumpScale = ( cl_weapon_jump ? cl_weapon_jump->value : 1.0f ) * ( 1.0f - 0.65f * g_flAimBlend );
	static float flOldVelZ = 0.0f;
	static float flLandOffset = 0.0f;
	static float flAirOffset = 0.0f;
	float flVelZ = pparams->simvel[2];

	if ( pparams->onground != -1 && flOldVelZ < -100.0f )
	{
		flLandOffset = flOldVelZ * 0.022f;
		if ( flLandOffset < -7.5f )
			flLandOffset = -7.5f;
	}
	flOldVelZ = flVelZ;

	float flTargetAir = 0.0f;
	if ( flVelZ > 10.0f )
		flTargetAir = ( flVelZ / 280.0f ) * 4.8f;
	else if ( flVelZ < -10.0f )
		flTargetAir = ( flVelZ / 320.0f ) * 2.2f;

	if ( flTargetAir > 3.2f ) flTargetAir = 5.0f;
	if ( flTargetAir < -2.4f ) flTargetAir = -2.4f;

	flAirOffset += ( flTargetAir - flAirOffset ) * Q_min( pparams->frametime * 8.0f, 1.0f );
	flLandOffset += ( 0.0f - flLandOffset ) * Q_min( pparams->frametime * 10.0f, 1.0f );

	viewent->angles[PITCH] -= ( ( flLandOffset * 1.5f ) + ( flAirOffset * 2.2f ) ) * flJumpScale;
	viewent->angles[ROLL]  -= ( flLandOffset * 0.6f ) * flJumpScale;
	pparams->viewangles[PITCH] -= ( flLandOffset * 0.45f ) * flJumpScale;
}

void V_AddIdle( struct ref_params_s *pparams )
{
	pparams->viewangles[ROLL] += v_idlescale * sin( pparams->time * v_iroll_cycle.value ) * v_iroll_level.value;
	pparams->viewangles[PITCH] += v_idlescale * sin( pparams->time * v_ipitch_cycle.value ) * v_ipitch_level.value;
	pparams->viewangles[YAW] += v_idlescale * sin( pparams->time * v_iyaw_cycle.value ) * v_iyaw_level.value;
}

// 1.0 normal; baja hacia cl_ironsight_calm mientras apuntas (mas precision)
static float V_AimCalmScale( void )
{
	float k = cl_ironsight_calm ? cl_ironsight_calm->value : 0.2f;
	if ( k < 0.0f ) k = 0.0f;
	if ( k > 1.0f ) k = 1.0f;
	return 1.0f - ( 1.0f - k ) * g_flAimBlend;
}

void V_CalcViewRoll( struct ref_params_s *pparams )
{
	float side;
	cl_entity_t *viewentity;
	
	viewentity = gEngfuncs.GetEntityByIndex( pparams->viewentity );
	if( !viewentity )
		return;

	side = V_CalcRoll( viewentity->angles, pparams->simvel, pparams->movevars->rollangle, pparams->movevars->rollspeed );
	pparams->viewangles[ROLL] += side * V_AimCalmScale();

	if( pparams->health <= 0 && ( pparams->viewheight[2] != 0 ) )
	{
		pparams->viewangles[ROLL] = 80;
		return;
	}
}

void V_CalcIntermissionRefdef( struct ref_params_s *pparams )
{
	cl_entity_t *view;
	float old;

	view = gEngfuncs.GetViewModel();

	VectorCopy( pparams->simorg, pparams->vieworg );
	VectorCopy( pparams->cl_viewangles, pparams->viewangles );

	view->model = NULL;

	old = v_idlescale;
	v_idlescale = 1;
	V_AddIdle( pparams );

	if( gEngfuncs.IsSpectateOnly() )
	{
		VectorCopy( gHUD.m_Spectator.m_cameraOrigin, pparams->vieworg );
		VectorCopy( gHUD.m_Spectator.m_cameraAngles, pparams->viewangles );
	}

	v_idlescale = old;
	v_cl_angles = pparams->cl_viewangles;
	v_origin = pparams->vieworg;
	v_angles = pparams->viewangles;
}

#define ORIGIN_BACKUP 64
#define ORIGIN_MASK ( ORIGIN_BACKUP - 1 )

typedef struct {
	float Origins[ORIGIN_BACKUP][3];
	float OriginTime[ORIGIN_BACKUP];
	float Angles[ORIGIN_BACKUP][3];
	float AngleTime[ORIGIN_BACKUP];
	int CurrentOrigin;
	int CurrentAngle;
} viewinterp_t;

/*
==================
V_CalcNormalRefdef
==================
*/
void V_CalcNormalRefdef( struct ref_params_s *pparams )
{
	cl_entity_t *ent, *view;
	int i;
	vec3_t angles;
	float bob, waterOffset;
	static viewinterp_t ViewInterp;
	static float oldz = 0;
	static float lasttime;
	vec3_t camAngles( 0, 0, 0 ), camForward, camRight, camUp;
	cl_entity_t *pwater;

	if( gEngfuncs.IsSpectateOnly() )
	{
		ent = gEngfuncs.GetEntityByIndex( g_iUser2 );
	}
	else
	{
		ent = gEngfuncs.GetLocalPlayer();
	}

	view = gEngfuncs.GetViewModel();

	// Nivel de agua real del jugador (usado por health.cpp)
	g_iPlayerWaterLevel = pparams->waterlevel;

	// === CAMARA DE MUERTE: estado ===
	static bool  s_bWasDead = false;
	static float s_flDeathStart = 0.0f;
	static float s_flDeathYaw = 0.0f;
	bool bDeathCam = ( pparams->health <= 0 && cl_deathcam && cl_deathcam->value > 0.0f &&
	                   !gEngfuncs.IsSpectateOnly() );
	if ( bDeathCam && !s_bWasDead )
	{
		s_flDeathStart = pparams->time;
		s_flDeathYaw = dead_viewangles[YAW];
	}
	s_bWasDead = bDeathCam;

	// === ANIMACION DE GIRO RAPIDO 180° (spin180 / +spin180) ===
	if ( g_bSpin180Active )
	{
		if ( pparams->health <= 0 || g_bRespawnCamActive || g_bDrownAnimActive || gEngfuncs.IsSpectateOnly() )
		{
			g_bSpin180Active = false;
			g_flSpin180Start = -1.0f;
			g_flSpin180LastOffset = 0.0f;
		}
		else
		{
			if ( g_flSpin180Start < 0.0f || pparams->time < g_flSpin180Start )
				g_flSpin180Start = pparams->time;

			float flDur = ( cl_spin180_time && cl_spin180_time->value >= 0.05f ) ? cl_spin180_time->value : 0.18f;
			float t = ( pparams->time - g_flSpin180Start ) / flDur;
			if ( t >= 1.0f )
				t = 1.0f;

			// Curva ease-out: arranca rapido y frena limpio en 180° exactos
			float flInv = 1.0f - t;
			float flEase = 1.0f - flInv * flInv * flInv;
			float flTargetOffset = -180.0f * flEase;
			float flStep = flTargetOffset - g_flSpin180LastOffset;
			g_flSpin180LastOffset = flTargetOffset;

			vec3_t va;
			gEngfuncs.GetViewAngles( va );
			va[YAW] += flStep;
			while ( va[YAW] > 180.0f )  va[YAW] -= 360.0f;
			while ( va[YAW] < -180.0f ) va[YAW] += 360.0f;
			gEngfuncs.SetViewAngles( va );

			pparams->cl_viewangles[YAW] += flStep;
			pparams->viewangles[YAW]    += flStep;

			if ( t >= 1.0f )
			{
				g_bSpin180Active = false;
				g_flSpin180Start = -1.0f;
				g_flSpin180LastOffset = 0.0f;
			}
		}
	}

	// Si el jugador muere, desactiva el apuntado/sprint y marca pendiente para el checkpoint
	if ( pparams->health <= 0 )
	{
		V_SetAiming( false, true );
		if ( g_bSprinting )
		{
			g_bSprinting = false;
			gEngfuncs.pfnServerCmd( "_sv_sprint 0\n" );
		}
		g_bDiedPendingRespawn = true;
		g_bRespawnCamActive = false;
		g_bRespawnCamPending = false;
		g_bRespawnBarsActive = 0;
	}

	// Si murio y recargo su punto de control en campana: animacion de 3 segundos (intacta)
	if ( g_bDiedPendingRespawn && pparams->health > 0 && !gEngfuncs.IsSpectateOnly() )
	{
		g_bDiedPendingRespawn = false;
		if ( !V_IsTrainIntroMap() )
		{
			g_bRespawnCamActive    = true;
			g_bRespawnCamPending   = false;
			g_flRespawnCamStart    = pparams->time;
			g_flRespawnCamDuration = 3.00f;
			g_bRespawnTurnPlayed   = false;
			g_bRespawnZoomPlayed   = false;
			gEngfuncs.pfnServerCmd( "_checkpoint_respawn\n" );
		}
	}

	// Si Spawn() mando _respawncam 5 al cargar un mapa: fija inicio en el primer frame vivo
	if ( g_bRespawnCamPending && pparams->health > 0 && !gEngfuncs.IsSpectateOnly() )
	{
		g_bRespawnCamPending = false;
		if ( !V_IsTrainIntroMap() )
		{
			g_bRespawnCamActive  = true;
			g_flRespawnCamStart  = pparams->time;
			g_bRespawnTurnPlayed = false;
			g_bRespawnZoomPlayed = false;
		}
	}

	bool bRespawnCam = false;
	float flRespawnElapsed = 0.0f;
	if ( g_bRespawnCamActive && pparams->health > 0 && !gEngfuncs.IsSpectateOnly() )
	{
		if ( pparams->time < g_flRespawnCamStart )
			g_flRespawnCamStart = pparams->time;

		flRespawnElapsed = pparams->time - g_flRespawnCamStart;
		if ( flRespawnElapsed < g_flRespawnCamDuration )
		{
			bRespawnCam = true;
			V_SetAiming( false, false );
			g_bSprinting = false;
		}
		else
		{
			g_bRespawnCamActive = false;
			// Desbloquea movimiento y disparo al instante al llegar a primera persona
			gEngfuncs.pfnServerCmd( "_respawn_unfreeze\n" );
		}
	}

	// Barras negras cinematograficas solo para la entrada de mapa (5.00s tipo GTA V)
	g_bRespawnBarsActive = ( bRespawnCam && g_flRespawnCamDuration > 3.5f ) ? 1 : 0;

	// Estado de animacion final de ahogamiento (1ra persona forzada, sin arma, mirada hacia arriba)
	static float s_flDrownTiltStart = -1.0f;
	bool bDrownCam = ( g_bDrownAnimActive && pparams->health > 0 && !gEngfuncs.IsSpectateOnly() );
	if ( bDrownCam )
	{
		if ( s_flDrownTiltStart < 0.0f || pparams->time < s_flDrownTiltStart )
			s_flDrownTiltStart = pparams->time;
		V_SetAiming( false, false );
		g_bSprinting = false;
	}
	else
	{
		s_flDrownTiltStart = -1.0f;
	}

	g_bDeathCam = ( bDeathCam || bRespawnCam ) ? 1 : 0;

	vec3_t vecAimOffset, vecAimAngles;
	static vec3_t vecLastAimOffset( 0, 0, 0 ), vecLastAimAngles( 0, 0, 0 );
	char szVMName[128];
	bool bModelValid = V_GetViewModelNameLower( view, szVMName, sizeof( szVMName ) );
	bool bCanAim = V_GetWeaponIronSightOffset( view, vecAimOffset, vecAimAngles );

	// Muestra el boton de mira solo con armas que tienen mira (lo hacen los alias del cfg)
	if ( bModelValid )
	{
		static int s_iLastCanAim = -1;
		static float s_flNextBtnSync = 0.0f;
		int iCan = bCanAim ? 1 : 0;
		if ( iCan != s_iLastCanAim || pparams->time > s_flNextBtnSync || pparams->time < s_flNextBtnSync - 5.0f )
		{
			s_iLastCanAim = iCan;
			s_flNextBtnSync = pparams->time + 2.0f;
			gEngfuncs.pfnClientCmd( iCan ? "_mira_btn_show\n" : "_mira_btn_hide\n" );
		}
	}

	if ( bCanAim )
	{
		vecLastAimOffset = vecAimOffset;
		vecLastAimAngles = vecAimAngles;
	}
	else if ( g_bAiming && !bModelValid )
	{
		// El modelo no esta disponible en este frame: conserva la mira, no la canceles
		vecAimOffset = vecLastAimOffset;
		vecAimAngles = vecLastAimAngles;
	}
	else if ( g_bAiming )
	{
		// Cambio real a un arma sin mira (palanca, granada, etc.)
		V_SetAiming( false, true );
	}

	// Si cambias de arma mientras apuntas, sal de la mira
	if ( g_bAiming && bModelValid && strcmp( szVMName, g_szAimModel ) != 0 )
	{
		if ( cl_ironsight_keep && cl_ironsight_keep->value > 0.0f )
		{
			// Sigue apuntando con la nueva arma (si no tiene mira, ya se cancelo arriba)
			strncpy( g_szAimModel, szVMName, sizeof( g_szAimModel ) - 1 );
			g_szAimModel[sizeof( g_szAimModel ) - 1] = 0;
		}
		else
		{
			V_SetAiming( false, true );
		}
	}

	float flZoomSpeed = cl_ironsight_speed ? cl_ironsight_speed->value : 10.0f;
	float flTargetAimBlend = g_bAiming ? 1.0f : 0.0f;
	g_flAimBlend += ( flTargetAimBlend - g_flAimBlend ) * Q_min( pparams->frametime * flZoomSpeed, 1.0f );

	bob = V_CalcBob( pparams );

	VectorCopy( pparams->simorg, pparams->vieworg );
	pparams->vieworg[2] += bob ;
	VectorAdd( pparams->vieworg, pparams->viewheight, pparams->vieworg );

	if( pparams->health <= 0 )
	{
		VectorCopy( dead_viewangles, pparams->viewangles );
	}
	else
	{
		VectorCopy( pparams->cl_viewangles, pparams->viewangles );
	}

	gEngfuncs.V_CalcShake();
	gEngfuncs.V_ApplyShake( pparams->vieworg, pparams->viewangles, 1.0f );

	pparams->vieworg[0] += 1.0f / 32.0f;
	pparams->vieworg[1] += 1.0f / 32.0f;
	pparams->vieworg[2] += 1.0f / 32.0f;

	waterOffset = 0;
	if( pparams->waterlevel >= 2 )
	{
		int contents, waterDist, waterEntity;
		vec3_t point;

		waterDist = cl_waterdist->value;

		if( pparams->hardware )
		{
			waterEntity = gEngfuncs.PM_WaterEntity( pparams->simorg );
			if( waterEntity >= 0 && waterEntity < pparams->max_entities )
			{
				pwater = gEngfuncs.GetEntityByIndex( waterEntity );
				if( pwater && ( pwater->model != NULL ) )
				{
					waterDist += ( pwater->curstate.scale * 16.0f );
				}
			}
		}
		
		VectorCopy( pparams->vieworg, point );

		if( pparams->waterlevel == 2 )	
		{
			point[2] -= waterDist;
			for( i = 0; i < waterDist; i++ )
			{
				contents = gEngfuncs.PM_PointContents( point, NULL );
				if( contents > CONTENTS_WATER )
					break;
				point[2] += 1;
			}
			waterOffset = ( point[2] + waterDist ) - pparams->vieworg[2];
		}
		else
		{
			point[2] += waterDist;
			for( i = 0; i < waterDist; i++ )
			{
				contents = gEngfuncs.PM_PointContents( point, NULL );
				if( contents <= CONTENTS_WATER )
					break;
				point[2] -= 1;
			}
			waterOffset = ( point[2] - waterDist ) - pparams->vieworg[2];
		}
	}

	pparams->vieworg[2] += waterOffset;

	V_CalcViewRoll( pparams );
	V_AddIdle( pparams );

	if( pparams->health <= 0 )
	{
		VectorCopy( dead_viewangles, angles );
	}
	else
	{
		VectorCopy( pparams->cl_viewangles, angles );
	}

	AngleVectors( angles, pparams->forward, pparams->right, pparams->up );

	// === MEJORA SUTIL DE CAMARA DEL JUGADOR AL MOVERSE / STRAFE ===
	float flCamTilt = ( cl_cam_tilt ? cl_cam_tilt->value : 1.0f ) * V_AimCalmScale();
	if ( flCamTilt > 0.0f && pparams->health > 0 && !bDrownCam )
	{
		static float flCamSideTilt = 0.0f;
		float flSideVelCam = DotProduct( pparams->simvel, pparams->right );
		flCamSideTilt += ( flSideVelCam - flCamSideTilt ) * Q_min( pparams->frametime * 7.0f, 1.0f );

		// Inclinacion leve de camara al moverse lateralmente (como en BF3)
		pparams->viewangles[ROLL] += ( flCamSideTilt / 320.0f ) * 1.4f * flCamTilt;

		// Cabeceo muy leve de camara siguiendo los pasos
		float flCamSpeed = pparams->simvel.Length2D();
		if ( pparams->onground != -1 && flCamSpeed > 30.0f )
		{
			float flStepRatio = Q_min( flCamSpeed / 320.0f, 1.0f );
			pparams->viewangles[ROLL]  += sin( pparams->time * 8.5f ) * 0.45f * flStepRatio * flCamTilt;
			pparams->viewangles[PITCH] += fabs( cos( pparams->time * 8.5f ) ) * 0.35f * flStepRatio * flCamTilt;
		}
	}

	if( pparams->maxclients <= 1 )
	{
		for( i = 0; i < 3; i++ )
		{
			pparams->vieworg[i] += scr_ofsx->value*pparams->forward[i] + scr_ofsy->value*pparams->right[i] + scr_ofsz->value*pparams->up[i];
		}
	}

	if( CL_IsThirdPerson() && !bDeathCam && !bRespawnCam && !bDrownCam )
	{
		vec3_t ofs;

		// === CAMARA SOBRE EL HOMBRO (estilo GTA V) al tener un arma de fuego ===
		static bool s_bTPGun = false;
		if ( bModelValid )
		{
			// Palanca, granadas, satchel, tripmine y snarks: camara normal
			s_bTPGun = !( strstr( szVMName, "crowbar" ) || strstr( szVMName, "grenade" ) ||
			              strstr( szVMName, "satchel" ) || strstr( szVMName, "tripmine" ) ||
			              strstr( szVMName, "squeak" ) );
		}
		bool bTPWant = ( cl_tpaim && cl_tpaim->value > 0.0f && pparams->health > 0 && s_bTPGun );
		if ( bTPWant != g_bTPAimOn )
		{
			g_bTPAimOn = bTPWant;
			if ( bTPWant )
				gEngfuncs.pfnClientCmd( "_tpaim_on\n" );
			else if ( gEngfuncs.pfnGetCvarFloat( "cam_idealdist" ) > 87.0f )
				gEngfuncs.pfnClientCmd( "_tpaim_off_far\n" );
			else
				gEngfuncs.pfnClientCmd( "_tpaim_off\n" );
		}
		g_flTPAimDist = cl_tpaim_dist ? cl_tpaim_dist->value : 55.0f;
		float flTPTarget = bTPWant ? 1.0f : 0.0f;
		g_flTPAimBlend += ( flTPTarget - g_flTPAimBlend ) * Q_min( pparams->frametime * 7.0f, 1.0f );
		if ( fabs( g_flTPAimBlend - flTPTarget ) < 0.002f )
			g_flTPAimBlend = flTPTarget;

		ofs[0] = ofs[1] = ofs[2] = 0.0f;
		CL_CameraOffset( (float *)&ofs );

		VectorCopy( ofs, camAngles );
		camAngles[ROLL]	= 0;

		AngleVectors( camAngles, camForward, camRight, camUp );

		g_flTPShoulderSign += ( g_flTPShoulderSignTarget - g_flTPShoulderSign ) * Q_min( pparams->frametime * 9.0f, 1.0f );
		if ( fabs( g_flTPShoulderSign - g_flTPShoulderSignTarget ) < 0.002f )
			g_flTPShoulderSign = g_flTPShoulderSignTarget;

		float flTPSide = ( cl_tpaim_x ? cl_tpaim_x->value : 18.0f ) * g_flTPAimBlend * g_flTPShoulderSign;
		float flTPUp   = ( cl_tpaim_z ? cl_tpaim_z->value : 4.0f ) * g_flTPAimBlend;
		for( i = 0; i < 3; i++ )
		{
			pparams->vieworg[i] += -ofs[2] * camForward[i] + camRight[i] * flTPSide + camUp[i] * flTPUp;
		}

		// Convergencia al crosshair en 3ra persona (solo cuando cl_tpaim esta activo con armas)
		if ( g_flTPAimBlend > 0.001f )
		{
			vec3_t vecEye, vecAimForward, vecTraceEnd, vecHitPos, vecCamDir, vecTargetCamAngles;
			VectorAdd( pparams->simorg, pparams->viewheight, vecEye );
			AngleVectors( pparams->cl_viewangles, vecAimForward, NULL, NULL );
			VectorMA( vecEye, 4096.0f, vecAimForward, vecTraceEnd );

			int iLocalIdx = ent ? ent->index : 1;
			int iIgnoreEnt = -1;
			pmtrace_t *pTrace = NULL;
			for ( int loop = 0; loop < 4; loop++ )
			{
				pTrace = gEngfuncs.PM_TraceLine( vecEye, vecTraceEnd, PM_TRACELINE_PHYSENTSONLY, 2, iIgnoreEnt );
				if ( !pTrace || pTrace->ent <= 0 )
					break;
				if ( PM_GetPhysEntInfo( pTrace->ent ) == iLocalIdx )
				{
					iIgnoreEnt = pTrace->ent;
					continue;
				}
				break;
			}
			if ( pTrace )
			{
				VectorCopy( pTrace->endpos, vecHitPos );
			}
			else
			{
				VectorCopy( vecTraceEnd, vecHitPos );
			}

			VectorSubtract( vecHitPos, pparams->vieworg, vecCamDir );
			if ( Length( vecCamDir ) > 4.0f && DotProduct( vecCamDir, camForward ) > 0.0f )
			{
				VectorAngles( vecCamDir, vecTargetCamAngles );
				vecTargetCamAngles[PITCH] = -vecTargetCamAngles[PITCH];
				vecTargetCamAngles[ROLL]  = 0.0f;

				for ( int a = 0; a < 2; a++ )
				{
					float d = vecTargetCamAngles[a] - camAngles[a];
					while ( d > 180.0f ) d -= 360.0f;
					while ( d < -180.0f ) d += 360.0f;
					camAngles[a] += d * g_flTPAimBlend;
				}
			}
		}
	}
	else
	{
		// Fuera de tercera persona: reinicia la camara sobre el hombro
		g_flTPAimBlend = 0.0f;
		g_bTPAimOn = false;
	}

	if( bDeathCam )
	{
		// Camara cinematografica: empieza de frente/lateral al cuerpo y se aleja girando despacio
		float t = pparams->time - s_flDeathStart;
		if( t < 0.0f ) t = 0.0f;
		float blend = Q_min( t / 0.8f, 1.0f );
		blend = blend * blend * ( 3.0f - 2.0f * blend );	// smoothstep

		float flDist  = ( cl_deathcam_dist ? cl_deathcam_dist->value : 110.0f );
		float flPitch = ( cl_deathcam_pitch ? cl_deathcam_pitch->value : 25.0f );
		float flSpeed = ( cl_deathcam_speed ? cl_deathcam_speed->value : 12.0f );
		float flSide  = ( cl_deathcam_side ? cl_deathcam_side->value : 140.0f );

		vec3_t focus;
		VectorCopy( pparams->simorg, focus );
		focus[2] += 6.0f;	// centro aproximado del cuerpo caido

		camAngles[PITCH] = flPitch * blend;
		camAngles[YAW]   = s_flDeathYaw + flSide + t * flSpeed;
		camAngles[ROLL]  = 0.0f;

		V_GetChaseOrigin( camAngles, focus, flDist * ( 0.4f + 0.6f * blend ), pparams->vieworg );
		VectorCopy( camAngles, pparams->viewangles );
		gEngfuncs.V_ApplyShake( pparams->vieworg, pparams->viewangles, 1.0f );
		VectorCopy( pparams->viewangles, angles );
		AngleVectors( pparams->viewangles, pparams->forward, pparams->right, pparams->up );
	}
	else if( bRespawnCam )
	{
		bool bShortCam = ( g_flRespawnCamDuration <= 3.5f );
		float t = flRespawnElapsed;
		if ( t < 0.0f ) t = 0.0f;

		float baseYaw   = pparams->cl_viewangles[YAW];
		float basePitch = pparams->cl_viewangles[PITCH];

		vec3_t chestFocus;
		chestFocus[0] = pparams->simorg[0] + pparams->viewheight[0] * 0.80f;
		chestFocus[1] = pparams->simorg[1] + pparams->viewheight[1] * 0.80f;
		chestFocus[2] = pparams->simorg[2] + pparams->viewheight[2] * 0.80f;

		vec3_t headFocus;
		VectorAdd( pparams->simorg, pparams->viewheight, headFocus );

		vec3_t focus;
		float flDist = 64.0f;

		if ( bShortCam )
		{
			// 3.00s: punto de control tras morir (intacta)
			float t1 = 0.85f;
			float t2 = 1.20f;
			float t3 = 2.10f;
			float t4 = 3.00f;

			if ( t < t1 )
			{
				VectorCopy( chestFocus, focus );
				camAngles[PITCH] = 10.0f;
				camAngles[YAW]   = baseYaw + 145.0f;
				camAngles[ROLL]  = 0.0f;
				flDist = 72.0f;
			}
			else if ( t < t2 )
			{
				if ( !g_bRespawnTurnPlayed )
				{
					g_bRespawnTurnPlayed = true;
					gEngfuncs.pfnPlaySoundByName( "misc/respawn_turn.wav", 1.0f );
				}
				float u = ( t - t1 ) / ( t2 - t1 );
				u = u * u * ( 3.0f - 2.0f * u );
				VectorCopy( chestFocus, focus );
				camAngles[PITCH] = 10.0f;
				camAngles[YAW]   = baseYaw + 145.0f * ( 1.0f - u );
				camAngles[ROLL]  = 0.0f;
				flDist = 72.0f - 10.0f * u;
			}
			else if ( t < t3 )
			{
				VectorCopy( chestFocus, focus );
				camAngles[PITCH] = 10.0f;
				camAngles[YAW]   = baseYaw;
				camAngles[ROLL]  = 0.0f;
				flDist = 62.0f;
			}
			else
			{
				if ( !g_bRespawnZoomPlayed )
				{
					g_bRespawnZoomPlayed = true;
					gEngfuncs.pfnPlaySoundByName( "misc/respawn_zoom.wav", 1.0f );
				}
				float u = ( t - t3 ) / ( t4 - t3 );
				if ( u < 0.0f ) u = 0.0f;
				if ( u > 1.0f ) u = 1.0f;
				float z = u * ( 1.6f - 0.6f * u );
				focus[0] = chestFocus[0] + ( headFocus[0] - chestFocus[0] ) * z;
				focus[1] = chestFocus[1] + ( headFocus[1] - chestFocus[1] ) * z;
				focus[2] = chestFocus[2] + ( headFocus[2] - chestFocus[2] ) * z;
				camAngles[PITCH] = 10.0f + ( basePitch - 10.0f ) * z;
				camAngles[YAW]   = baseYaw;
				camAngles[ROLL]  = 0.0f;
				flDist = 62.0f * ( 1.0f - z );
			}
		}
		else
		{
			// 5.00s: entrada a mapa estilo GTA V (arriba -> baja a espalda -> zoom a cabeza)
			float t1 = 1.40f;
			float t2 = 2.60f;
			float t3 = 3.80f;
			float t4 = 5.00f;

			if ( t < t1 )
			{
				float u = t / t1;
				u = u * u * ( 3.0f - 2.0f * u );
				VectorCopy( chestFocus, focus );
				focus[2] += 18.0f * ( 1.0f - u );
				camAngles[PITCH] = 82.0f - 24.0f * u;
				camAngles[YAW]   = baseYaw + 35.0f * ( 1.0f - u );
				camAngles[ROLL]  = 0.0f;
				flDist = 240.0f - 80.0f * u;
			}
			else if ( t < t2 )
			{
				if ( !g_bRespawnTurnPlayed )
				{
					g_bRespawnTurnPlayed = true;
					gEngfuncs.pfnPlaySoundByName( "misc/respawn_turn.wav", 1.0f );
				}
				float u = ( t - t1 ) / ( t2 - t1 );
				u = u * u * ( 3.0f - 2.0f * u );
				VectorCopy( chestFocus, focus );
				camAngles[PITCH] = 58.0f + ( 10.0f - 58.0f ) * u;
				camAngles[YAW]   = baseYaw;
				camAngles[ROLL]  = 0.0f;
				flDist = 160.0f + ( 62.0f - 160.0f ) * u;
			}
			else if ( t < t3 )
			{
				VectorCopy( chestFocus, focus );
				camAngles[PITCH] = 10.0f;
				camAngles[YAW]   = baseYaw;
				camAngles[ROLL]  = 0.0f;
				flDist = 62.0f;
			}
			else
			{
				if ( !g_bRespawnZoomPlayed )
				{
					g_bRespawnZoomPlayed = true;
					gEngfuncs.pfnPlaySoundByName( "misc/respawn_zoom.wav", 1.0f );
				}
				float u = ( t - t3 ) / ( t4 - t3 );
				if ( u < 0.0f ) u = 0.0f;
				if ( u > 1.0f ) u = 1.0f;
				float z = u * ( 1.6f - 0.6f * u );
				focus[0] = chestFocus[0] + ( headFocus[0] - chestFocus[0] ) * z;
				focus[1] = chestFocus[1] + ( headFocus[1] - chestFocus[1] ) * z;
				focus[2] = chestFocus[2] + ( headFocus[2] - chestFocus[2] ) * z;
				camAngles[PITCH] = 10.0f + ( basePitch - 10.0f ) * z;
				camAngles[YAW]   = baseYaw;
				camAngles[ROLL]  = 0.0f;
				flDist = 62.0f * ( 1.0f - z );
			}
		}

		if ( flDist > 1.0f )
		{
			V_GetChaseOrigin( camAngles, focus, flDist, pparams->vieworg );
		}
		else
		{
			VectorCopy( focus, pparams->vieworg );
		}
		VectorCopy( camAngles, pparams->viewangles );
		VectorCopy( camAngles, angles );
		AngleVectors( camAngles, pparams->forward, pparams->right, pparams->up );
	}
	else if ( bDrownCam )
	{
		// Animacion final de ahogamiento: primera persona mirando lentamente hacia arriba
		float d = ( pparams->time - s_flDrownTiltStart ) / 1.40f;
		if ( d < 0.0f ) d = 0.0f;
		if ( d > 1.0f ) d = 1.0f;
		d = d * d * ( 3.0f - 2.0f * d );
		pparams->viewangles[PITCH] = pparams->viewangles[PITCH] + ( -68.0f - pparams->viewangles[PITCH] ) * d;
		pparams->viewangles[ROLL]  = 0.0f;
		VectorCopy( pparams->viewangles, angles );
		AngleVectors( angles, pparams->forward, pparams->right, pparams->up );
	}

	if( pparams->health <= 0 )
	{
		VectorCopy( dead_viewangles, view->angles );
	}
	else
	{
		VectorCopy( pparams->cl_viewangles, view->angles );
	}

	V_CalcGunAngle( pparams );

	VectorCopy( pparams->simorg, view->origin );      
	view->origin[2] += waterOffset;
	VectorAdd( view->origin, pparams->viewheight, view->origin );

	gEngfuncs.V_ApplyShake( view->origin, view->angles, 0.9f );

	for( i = 0; i < 3; i++ )
	{
		view->origin[i] += bob * 0.4f * pparams->forward[i];
	}
	view->origin[2] += bob;

	view->origin[2] -= 1.0f;

	if( pparams->viewsize == 110.0f )
	{
		view->origin[2] += 1.0f;
	}
	else if( pparams->viewsize == 100.0f )
	{
		view->origin[2] += 2.0f;
	}
	else if( pparams->viewsize == 90.0f )
	{
		view->origin[2] += 1.0f;
	}
	else if( pparams->viewsize == 80.0f )
	{
		view->origin[2] += 0.5f;
	}

	// Retraso fisico de arma estilo Half-Life 2
	V_CalcViewModelLag( pparams, view->origin, view->angles, pparams->viewangles );

	// Desplazamiento fisico lateral de brazos al hacer strafe (estilo Battlefield 3)
	float flStrafeScalePos = ( cl_weapon_strafe ? cl_weapon_strafe->value : 1.0f ) * ( 1.0f - g_flAimBlend );
	static float flBodyStrafePos = 0.0f;
	float flSideVel = DotProduct( pparams->simvel, pparams->right );
	flBodyStrafePos += ( flSideVel - flBodyStrafePos ) * Q_min( pparams->frametime * 8.0f, 1.0f );
	VectorMA( view->origin, -flBodyStrafePos * 0.0055f * flStrafeScalePos, pparams->right, view->origin );

	// Desplazamiento vertical de brazos al saltar y caer (equilibrado)
	float flJumpScalePos = ( cl_weapon_jump ? cl_weapon_jump->value : 1.0f ) * ( 1.0f - 0.65f * g_flAimBlend );
	static float flBodyAirZ = 0.0f;
	float flTargetZ = ( pparams->simvel[ 2 ] / 320.0f ) * -2.4f;
	if ( flTargetZ > 2.6f ) flTargetZ = 2.6f;
	if ( flTargetZ < -2.6f ) flTargetZ = -2.6f;
	flBodyAirZ += ( flTargetZ - flBodyAirZ ) * Q_min( pparams->frametime * 8.0f, 1.0f );
	view->origin[ 2 ] += flBodyAirZ * flJumpScalePos;

	// === VAIVEN EN ARCO (FIGURA EN U) AL CAMINAR / CORRER (ESTILO BF3 / GMOD) ===
	float flWalkBobScale = cl_weapon_walkbob ? cl_weapon_walkbob->value : 1.0f;
	if ( g_flAimBlend > 0.001f )
		flWalkBobScale *= ( 1.0f - 0.85f * g_flAimBlend ); // Baja suavemente al 15% al apuntar (vaiven HL2 sutil)
	else if ( g_bSprinting )
		flWalkBobScale *= 1.35f; // Vaiven mas energico al usar +supercorrer

	static float flBobBlend = 0.0f;
	float flWalkSpeed = pparams->simvel.Length2D();
	float flTargetBlend = ( pparams->onground != -1 && flWalkSpeed > 20.0f ) ? Q_min( flWalkSpeed / 320.0f, 1.15f ) : 0.0f;
	
	// Suaviza el inicio y fin del paso para que no corte de golpe al detenerse
	flBobBlend += ( flTargetBlend - flBobBlend ) * Q_min( pparams->frametime * 9.0f, 1.0f );

	if ( flBobBlend > 0.001f && flWalkBobScale > 0.0f )
	{
		// Vaiven de Half-Life 2 (CalcViewmodelBob / AddViewmodelBob de Source).
		// El ciclo avanza segun la velocidad (despacio = balanceo lento, rapido = balanceo rapido)
		// y el movimiento es un "8": el lateral tarda el doble que el vertical.
		static float flHL2BobTime = 0.0f;
		flHL2BobTime += pparams->frametime * flBobBlend;
		flHL2BobTime = fmodf( flHL2BobTime, 0.9f );

		const float flCycleMax = 0.45f;   // HL2_BOB_CYCLE_MAX
		const float flBobUp    = 0.5f;    // HL2_BOB_UP
		const float flBobFovComp = 1.5f;  // compensa el FOV ancho (HL2 usa 54 en el arma)

		// amplitud base de HL2: velocidad * 0.005 (a 320 u/s = 1.6); flBobBlend ya es velocidad / 320
		float flBobAmp = 1.6f * flBobBlend;

		// --- balanceo vertical (ciclo de 0.45 s) ---
		float flCycle = flHL2BobTime - (int)( flHL2BobTime / flCycleMax ) * flCycleMax;
		flCycle /= flCycleMax;
		if ( flCycle < flBobUp )
			flCycle = M_PI_F * flCycle / flBobUp;
		else
			flCycle = M_PI_F + M_PI_F * ( flCycle - flBobUp ) / ( 1.0f - flBobUp );
		float flVertBob = flBobAmp * 0.3f + flBobAmp * 0.7f * sin( flCycle );
		flVertBob = Q_min( Q_max( flVertBob, -7.0f ), 4.0f );

		// --- balanceo lateral (ciclo doble: 0.9 s) ---
		flCycle = flHL2BobTime - (int)( flHL2BobTime / ( flCycleMax * 2.0f ) ) * flCycleMax * 2.0f;
		flCycle /= flCycleMax * 2.0f;
		if ( flCycle < flBobUp )
			flCycle = M_PI_F * flCycle / flBobUp;
		else
			flCycle = M_PI_F + M_PI_F * ( flCycle - flBobUp ) / ( 1.0f - flBobUp );
		float flLatBob = flBobAmp * 0.3f + flBobAmp * 0.7f * sin( flCycle );
		flLatBob = Q_min( Q_max( flLatBob, -7.0f ), 4.0f );

		// cl_weapon_walkbob (y los ajustes de apuntar / correr de arriba) escalan todo
		flVertBob *= flWalkBobScale * flBobFovComp;
		flLatBob  *= flWalkBobScale * flBobFovComp;

		// AddViewmodelBob de HL2
		VectorMA( view->origin, flVertBob * 0.1f, pparams->forward, view->origin );
		view->origin[2] += flVertBob * 0.1f;

		view->angles[ROLL]  += flVertBob * 0.5f;
		view->angles[PITCH] += flVertBob * 0.4f;   // (el pitch del arma va invertido en GoldSrc)
		view->angles[YAW]   -= flLatBob * 0.3f;

		VectorMA( view->origin, flLatBob * 0.8f, pparams->right, view->origin );
	}

	// === DESPLAZAMIENTO VISUAL DE IRON SIGHT AL CENTRO ===
	if ( g_flAimBlend > 0.001f )
	{
		float flExtraX = cl_ironsight_x ? cl_ironsight_x->value : 0.0f;
		float flExtraY = cl_ironsight_y ? cl_ironsight_y->value : 0.0f;
		float flExtraZ = cl_ironsight_z ? cl_ironsight_z->value : 0.0f;
		VectorMA( view->origin, ( vecAimOffset[0] + flExtraY ) * g_flAimBlend, pparams->forward, view->origin );
		VectorMA( view->origin, ( vecAimOffset[1] + flExtraX ) * g_flAimBlend, pparams->right, view->origin );
		VectorMA( view->origin, ( vecAimOffset[2] + flExtraZ ) * g_flAimBlend, pparams->up, view->origin );

		view->angles[PITCH] += vecAimAngles[PITCH] * g_flAimBlend;
		view->angles[YAW]   += vecAimAngles[YAW] * g_flAimBlend;
		view->angles[ROLL]  += vecAimAngles[ROLL] * g_flAimBlend;
	}

	// Ocultar el arma durante la animacion final de ahogamiento
	if ( bDrownCam && view )
	{
		view->model = NULL;
	}

	VectorAdd( pparams->viewangles, pparams->punchangle, pparams->viewangles );
	VectorAdd( pparams->viewangles, (float *)&g_ev_punchangle, pparams->viewangles );
	V_DropPunchAngle( pparams->frametime, (float *)&g_ev_punchangle );

#if 1
	if( !pparams->smoothing && pparams->onground && pparams->simorg[2] - oldz > 0.0f )
	{
		float steptime;
		
		steptime = pparams->time - lasttime;
		if( steptime < 0 )
			steptime = 0;

		oldz += steptime * 150.0f;
		if( oldz > pparams->simorg[2] )
			oldz = pparams->simorg[2];
		if( pparams->simorg[2] - oldz > 18.0f )
			oldz = pparams->simorg[2]- 18.0f;
		pparams->vieworg[2] += oldz - pparams->simorg[2];
		view->origin[2] += oldz - pparams->simorg[2];
	}
	else
	{
		oldz = pparams->simorg[2];
	}
#endif
	{
		static float lastorg[3];
		vec3_t delta;

		VectorSubtract( pparams->simorg, lastorg, delta );

		if( Length( delta ) != 0.0f )
		{
			VectorCopy( pparams->simorg, ViewInterp.Origins[ViewInterp.CurrentOrigin & ORIGIN_MASK] );
			ViewInterp.OriginTime[ViewInterp.CurrentOrigin & ORIGIN_MASK] = pparams->time;
			ViewInterp.CurrentOrigin++;

			VectorCopy( pparams->simorg, lastorg );
		}
	}

	if( cl_vsmoothing && cl_vsmoothing->value &&
		( pparams->smoothing && ( pparams->maxclients > 1 ) ) )
	{
		int foundidx;
		float t;

		if( cl_vsmoothing->value < 0.0f )
		{
			gEngfuncs.Cvar_SetValue( "cl_vsmoothing", 0.0f );
		}

		t = pparams->time - cl_vsmoothing->value;

		for( i = 1; i < ORIGIN_MASK; i++ )
		{
			foundidx = ViewInterp.CurrentOrigin - 1 - i;
			if( ViewInterp.OriginTime[foundidx & ORIGIN_MASK] <= t )
				break;
		}

		if( i < ORIGIN_MASK && ViewInterp.OriginTime[foundidx & ORIGIN_MASK] != 0.0f )
		{
			vec3_t delta;
			double frac;
			double dt;
			vec3_t neworg;

			dt = ViewInterp.OriginTime[( foundidx + 1 ) & ORIGIN_MASK] - ViewInterp.OriginTime[foundidx & ORIGIN_MASK];
			if( dt > 0.0 )
			{
				frac = ( t - ViewInterp.OriginTime[foundidx & ORIGIN_MASK] ) / dt;
				frac = Q_min( 1.0, frac );
				VectorSubtract( ViewInterp.Origins[( foundidx + 1 ) & ORIGIN_MASK], ViewInterp.Origins[foundidx & ORIGIN_MASK], delta );
				VectorMA( ViewInterp.Origins[foundidx & ORIGIN_MASK], frac, delta, neworg );

				if( Length( delta ) < 64.0f )
				{
					VectorSubtract( neworg, pparams->simorg, delta );

					VectorAdd( pparams->simorg, delta, pparams->simorg );
					VectorAdd( pparams->vieworg, delta, pparams->vieworg );
					VectorAdd( view->origin, delta, view->origin );
				}
			}
		}
	}

	v_angles = pparams->viewangles;
	v_client_aimangles = pparams->cl_viewangles;
	v_lastAngles = pparams->viewangles;

	if( CL_IsThirdPerson() && !bDrownCam )
	{
		VectorCopy( camAngles, pparams->viewangles );
	}

	{
		float pitch = ( bDeathCam || bRespawnCam ) ? 0.0f : pparams->viewangles[0];
		if( pitch > 180.0f )
			pitch -= 360.0f;
		else if( pitch < -180.0f )
			pitch += 360.0f;
		pitch /= -3.0f;

		ent->angles[0] = pitch;
		ent->curstate.angles[0] = pitch;
		ent->prevstate.angles[0] = pitch;
		ent->latched.prevangles[0] = pitch;
	}

	if( pparams->viewentity > pparams->maxclients )
	{
		cl_entity_t *viewentity;
		viewentity = gEngfuncs.GetEntityByIndex( pparams->viewentity );
		if( viewentity )
		{
			VectorCopy( viewentity->origin, pparams->vieworg );
			VectorCopy( viewentity->angles, pparams->viewangles );
			v_angles = pparams->viewangles;
		}
	}

	if( cl_viewbob && cl_viewbob->value )
	{
		VectorCopy( view->origin, view->curstate.origin );
		VectorCopy( view->origin, view->latched.prevorigin );
		VectorCopy( view->angles, view->curstate.angles );
		VectorCopy( view->angles, view->latched.prevangles );
	}

	// === REVOLVER 2 BRAZOS (IRON SIGHT) Y ANIMACIONES DE +SUPERCORRER (7 ARMAS) ===
	V_UpdateViewModelAnims( pparams, view, bModelValid ? szVMName : NULL, bDrownCam, bDeathCam );

	// === CONGELAR IDLE AL APUNTAR (PERMITE RECARGA Y DISPARO) ===
	if ( view && view->model )
	{
		bool bIsIdleSeq = false;
		studiohdr_t *pstudiohdr = (studiohdr_t *)IEngineStudio.Mod_Extradata( view->model );
		if ( pstudiohdr && view->curstate.sequence < pstudiohdr->numseq )
		{
			mstudioseqdesc_t *pseqdesc = (mstudioseqdesc_t *)((byte *)pstudiohdr + pstudiohdr->seqindex) + view->curstate.sequence;
			if ( strstr( pseqdesc->label, "idle" ) || strstr( pseqdesc->label, "fidget" ) || strstr( pseqdesc->label, "deep" ) )
				bIsIdleSeq = true;
		}

		if ( g_bAiming && bIsIdleSeq )
			view->curstate.framerate = 0.0f;
		else if ( view->curstate.framerate == 0.0f )
			view->curstate.framerate = 1.0f;
	}

	// === TRANSICION SUAVE DE ZOOM (85 / 100 / 104) ===
	static float flBaseFOV = 100.0f;
	if ( gHUD.m_iFOV == 0 || gHUD.m_iFOV >= 95 )
	{
		float cvarFov = gEngfuncs.pfnGetCvarFloat( "default_fov" );
		if ( cvarFov >= 70.0f )
			flBaseFOV = cvarFov;
	}

	float flTargetFOV = flBaseFOV;
	if ( g_bAiming )
		flTargetFOV = cl_ironsight_fov ? cl_ironsight_fov->value : 85.0f;
	else if ( g_bSprinting )
		flTargetFOV = cl_sprint_fov ? cl_sprint_fov->value : 104.0f;

	g_flCurrentFOV += ( flTargetFOV - g_flCurrentFOV ) * Q_min( pparams->frametime * flZoomSpeed, 1.0f );

	if ( gHUD.m_iFOV == 0 || gHUD.m_iFOV >= 70 )
	{
		gHUD.m_iFOV = (int)( g_flCurrentFOV + 0.5f );
	}

	lasttime = pparams->time;
	v_origin = pparams->vieworg;
}

void V_SmoothInterpolateAngles( float * startAngle, float * endAngle, float * finalAngle, float degreesPerSec )
{
	float absd, frac, d, threshhold;
	
	NormalizeAngles( startAngle );
	NormalizeAngles( endAngle );

	for( int i = 0; i < 3; i++ )
	{
		d = endAngle[i] - startAngle[i];

		if( d > 180.0f )
		{
			d -= 360.0f;
		}
		else if( d < -180.0f )
		{
			d += 360.0f;
		}

		absd = fabs( d );

		if( absd > 0.01f )
		{
			frac = degreesPerSec * v_frametime;
			threshhold= degreesPerSec / 4.0f;

			if( absd < threshhold )
			{
				float h = absd / threshhold;
				h *= h;
				frac *= h;
			}

			if( frac > absd )
			{
				finalAngle[i] = endAngle[i];
			}
			else
			{
				if( d > 0.0f )
					finalAngle[i] = startAngle[i] + frac;
				else
					finalAngle[i] = startAngle[i] - frac;
			}
		}
		else
		{
			finalAngle[i] = endAngle[i];
		}
	}

	NormalizeAngles( finalAngle );
}

void V_GetChaseOrigin( float * angles, float * origin, float distance, float * returnvec )
{
	vec3_t vecEnd;
	vec3_t forward;
	vec3_t vecStart;
	pmtrace_t *trace = 0;
	int maxLoops = 8;
	int ignoreent = -1;
	
	cl_entity_t *ent = NULL;
	
	AngleVectors( angles, forward, NULL, NULL );
	VectorScale( forward, -1, forward );
	VectorCopy( origin, vecStart );
	VectorMA( vecStart, distance , forward, vecEnd );

	while( maxLoops > 0 )
	{
		trace = gEngfuncs.PM_TraceLine( vecStart, vecEnd, PM_TRACELINE_PHYSENTSONLY, 2, ignoreent );

		if( trace->ent <= 0 )
			break;

		ent = gEngfuncs.GetEntityByIndex( PM_GetPhysEntInfo( trace->ent ) );
		if( ent == NULL )
			break;

		if( ent->curstate.solid == SOLID_BSP && !ent->player ) 
			break;

		if( Distance( trace->endpos, vecEnd ) < 1.0f )
		{
			break;
		}
		else
		{
			ignoreent = trace->ent;
			VectorCopy( trace->endpos, vecStart );
		}

		maxLoops--;
	}

	assert( trace );
	VectorMA( trace->endpos, 4, trace->plane.normal, returnvec );
	v_lastDistance = Distance( trace->endpos, origin );
}

void V_GetSingleTargetCam( cl_entity_t * ent1, float * angle, float * origin )
{
	float newAngle[3]; float newOrigin[3]; 
	
	int flags = gHUD.m_Spectator.m_iObserverFlags;
	qboolean deadPlayer = ent1->player && ( ent1->curstate.solid == SOLID_NOT );
	
	float dfactor = ( flags & DRC_FLAG_DRAMATIC ) ? -1.0f : 1.0f;
	float distance = 112.0f + ( 16.0f * dfactor );
	
	if( flags & DRC_FLAG_FINAL )
		distance *= 2.0f;
	else if( deadPlayer )
		distance *= 1.5f;
		
	v_lastDistance += v_frametime * 32.0f;
	if( distance > v_lastDistance )
		distance = v_lastDistance;

	VectorCopy( ent1->origin, newOrigin );

	if( ent1->player )
	{
		if( deadPlayer )  
			newOrigin[2] += 2.0f;
		else
			newOrigin[2] += 17.0f;
	}
	else
		newOrigin[2]+= 8.0f;

	VectorCopy( ent1->angles, newAngle );

	if( flags & DRC_FLAG_FACEPLAYER )
		newAngle[1] += 180.0f;

	newAngle[0] += 12.5f * dfactor;

	if( flags & DRC_FLAG_FINAL )
		newAngle[0] = 22.5f; 

	if( flags & DRC_FLAG_SIDE )
		newAngle[1] += 22.5f;
	else
		newAngle[1] -= 22.5f;

	V_SmoothInterpolateAngles( v_lastAngles, newAngle, angle, 120.0f );
	V_GetChaseOrigin( angle, newOrigin, distance, origin );
}

float MaxAngleBetweenAngles( float *a1, float *a2 )
{
	float d, maxd = 0.0f;

	NormalizeAngles( a1 );
	NormalizeAngles( a2 );

	for( int i = 0; i < 3; i++ )
	{
		d = a2[i] - a1[i];
		if( d > 180.0f )
		{
			d -= 360.0f;
		}
		else if( d < -180.0f )
		{	
			d += 360.0f;
		}

		d = fabs( d );
		if( d > maxd )
			maxd = d;
	}

	return maxd;
}

void V_GetDoubleTargetsCam( cl_entity_t *ent1, cl_entity_t *ent2, float *angle, float *origin )
{
	float newAngle[3], newOrigin[3], tempVec[3];
	
	int flags = gHUD.m_Spectator.m_iObserverFlags;
	float dfactor = ( flags & DRC_FLAG_DRAMATIC ) ? -1.0f : 1.0f;
	float distance = 112.0f + ( 16.0f * dfactor );

	if( flags & DRC_FLAG_FINAL )
		distance *= 2.0f;
	
	v_lastDistance += v_frametime * 32.0f;
	if( distance > v_lastDistance )
		distance = v_lastDistance;

	VectorCopy( ent1->origin, newOrigin );

	if( ent1->player )
		newOrigin[2] += 17.0f;
	else
		newOrigin[2] += 8.0f;

	VectorSubtract( ent2->origin, ent1->origin, newAngle );
	VectorAngles( newAngle, newAngle );
	newAngle[0] = -newAngle[0];

	newAngle[0] += 12.5f * dfactor;

	if( flags & DRC_FLAG_SIDE )
		newAngle[1] += 22.5f;
	else
		newAngle[1] -= 22.5f;

	float d = MaxAngleBetweenAngles( v_lastAngles, newAngle );

	if( ( d < v_cameraFocusAngle) && ( v_cameraMode == CAM_MODE_RELAX ) )
	{
		VectorCopy( v_lastAngles, newAngle );
	}
	else if( ( d < v_cameraRelaxAngle ) && ( v_cameraMode == CAM_MODE_FOCUS ) )
	{
		v_cameraMode = CAM_MODE_RELAX;
	}
	else
	{
		v_cameraMode = CAM_MODE_FOCUS;
	}

	if( v_resetCamera || ( v_cameraMode == CAM_MODE_RELAX ) )
	{
		VectorCopy( newAngle, angle );
	}
	else
	{
		V_SmoothInterpolateAngles( v_lastAngles, newAngle, angle, 180.0f );
	}

	V_GetChaseOrigin( newAngle, newOrigin, distance, origin );

	if( v_lastDistance < 64.0f )
		origin[2] += 16.0f * ( 1.0f - ( v_lastDistance / 64.0f ) );

	VectorSubtract( ent2->origin, origin, tempVec );
	VectorAngles( tempVec, tempVec );
	tempVec[0] = -tempVec[0];
}

void V_GetDirectedChasePosition(cl_entity_t *ent1, cl_entity_t *ent2,float *angle, float *origin)
{
	if( v_resetCamera )
	{
		v_lastDistance = 4096.0f;
	}

	if( ( ent2 == (cl_entity_t*)0xFFFFFFFF ) || ( ent1->player && ( ent1->curstate.solid == SOLID_NOT ) ) )
	{
		V_GetSingleTargetCam( ent1, angle, origin );
	}
	else if( ent2 )
	{
		V_GetDoubleTargetsCam( ent1, ent2, angle, origin );
	}
	else
	{
		float newOrigin[3];
		int flags = gHUD.m_Spectator.m_iObserverFlags;
		float dfactor = ( flags & DRC_FLAG_DRAMATIC ) ? -1.0f : 1.0f;
		float distance = 112.0f + ( 16.0f * dfactor );

		if( flags & DRC_FLAG_FINAL )
			distance *= 2.0f;
		
		v_lastDistance += v_frametime * 32.0f;
		if( distance > v_lastDistance )
			distance = v_lastDistance;

		VectorCopy( ent1->origin, newOrigin );

		if( ent1->player )
			newOrigin[2] += 17.0f;
		else
			newOrigin[2] += 8.0f;

		V_GetChaseOrigin( angle, newOrigin, distance, origin );
	}

	VectorCopy( angle, v_lastAngles );
}

void V_GetChasePos( int target, float *cl_angles, float *origin, float *angles )
{
	cl_entity_t *ent = NULL;

	if( target ) 
	{
		ent = gEngfuncs.GetEntityByIndex( target );
	}
	
	if( !ent )
	{
		VectorCopy( vJumpAngles, angles );
		VectorCopy( vJumpOrigin, origin );
		return;
	}

	if( gHUD.m_Spectator.m_autoDirector->value )
	{
		if( g_iUser3 )
			V_GetDirectedChasePosition( ent, gEngfuncs.GetEntityByIndex( g_iUser3 ),
				angles, origin );
		else
			V_GetDirectedChasePosition( ent, (cl_entity_t*)0xFFFFFFFF,
				angles, origin );
	}
	else
	{
		if( cl_angles == NULL )
		{
			VectorCopy( ent->angles, angles );
			angles[0] *= -1.0f;
		}
		else
			VectorCopy( cl_angles, angles );

		VectorCopy( ent->origin, origin );
		origin[2] += 28.0f;

		V_GetChaseOrigin( angles, origin, cl_chasedist->value, origin );
	}

	v_resetCamera = false;	
}

void V_ResetChaseCam()
{
	v_resetCamera = true;
}

void V_GetInEyePos( int target, float *origin, float *angles )
{
	if( !target )
	{
		VectorCopy ( vJumpAngles, angles );
		VectorCopy ( vJumpOrigin, origin );
		return;
	}

	cl_entity_t *ent = gEngfuncs.GetEntityByIndex( target );
	if( !ent )
		return;

	VectorCopy( ent->origin, origin );
	VectorCopy( ent->angles, angles );

	angles[PITCH] *= -3.0f;

	if( ent->curstate.solid == SOLID_NOT )
	{
		angles[ROLL] = 80.0f;
		origin[2] += -8.0f;
	}
	else if( ent->curstate.usehull == 1 )
		origin[2] += 12.0f;
	else
		origin[2] += 28.0f;
}

void V_GetMapFreePosition( float *cl_angles, float *origin, float *angles )
{
	vec3_t forward;
	vec3_t zScaledTarget;

	VectorCopy( cl_angles, angles );
	angles[0] = 51.25f + 38.75f * ( angles[0] / 90.0f );

	zScaledTarget[0] = gHUD.m_Spectator.m_mapOrigin[0];
	zScaledTarget[1] = gHUD.m_Spectator.m_mapOrigin[1];
	zScaledTarget[2] = gHUD.m_Spectator.m_mapOrigin[2] * ( ( 90.0f - angles[0] ) / 90.0f );

	AngleVectors( angles, forward, NULL, NULL );
	VectorNormalize( forward );

	VectorMA( zScaledTarget, -( 4096.0f / gHUD.m_Spectator.m_mapZoom ), forward, origin );
}

void V_GetMapChasePosition( int target, float *cl_angles, float *origin, float *angles )
{
	vec3_t forward;

	if( target )
	{
		cl_entity_t *ent = gEngfuncs.GetEntityByIndex( target );

		if( gHUD.m_Spectator.m_autoDirector->value )
		{
			V_GetChasePos( target, cl_angles, origin, angles );
			VectorCopy( ent->origin, origin );
			angles[0] = 45.0f;
		}
		else
		{
			VectorCopy( cl_angles, angles );
			VectorCopy( ent->origin, origin );
			angles[0] = 51.25f + 38.75f * ( angles[0] / 90.0f );
		}
	}
	else
	{
		VectorCopy( cl_angles, angles );
		angles[0] = 51.25f + 38.75f * ( angles[0] / 90.0f );
	}

	origin[2] *= ( ( 90.0f - angles[0] ) / 90.0f );
	angles[2] = 0.0f;

	AngleVectors( angles, forward, NULL, NULL );
	VectorNormalize( forward );

	VectorMA( origin, -1536.0f, forward, origin ); 
}

int V_FindViewModelByWeaponModel( int weaponindex )
{
	static const char *modelmap[][2] =
	{
		{ "models/p_crossbow.mdl",	"models/v_crossbow.mdl" },
		{ "models/p_crowbar.mdl",	"models/v_crowbar.mdl" },
		{ "models/p_egon.mdl",		"models/v_egon.mdl" },
		{ "models/p_gauss.mdl",		"models/v_gauss.mdl" },
		{ "models/p_9mmhandgun.mdl",	"models/v_9mmhandgun.mdl" },
		{ "models/p_grenade.mdl",	"models/v_grenade.mdl" },
		{ "models/p_hgun.mdl",		"models/v_hgun.mdl" },
		{ "models/p_9mmAR.mdl",		"models/v_9mmAR.mdl" },
		{ "models/p_357.mdl",		"models/v_357.mdl" },
		{ "models/p_rpg.mdl",		"models/v_rpg.mdl" },
		{ "models/p_shotgun.mdl",	"models/v_shotgun.mdl" },
		{ "models/p_squeak.mdl",	"models/v_squeak.mdl" },
		{ "models/p_tripmine.mdl",	"models/v_tripmine.mdl" },
		{ "models/p_satchel_radio.mdl",	"models/v_satchel_radio.mdl" },
		{ "models/p_satchel.mdl",	"models/v_satchel.mdl" },
		{ NULL, NULL }
	};

	struct model_s *weaponModel = IEngineStudio.GetModelByIndex( weaponindex );
	if( weaponModel )
	{
		int len = strlen( weaponModel->name );
		int i = 0;

		while( modelmap[i][0] != NULL )
		{
			if( !strnicmp( weaponModel->name, modelmap[i][0], len ) )
			{
				return gEngfuncs.pEventAPI->EV_FindModelIndex( modelmap[i][1] );
			}
			i++;
		}
		return 0;
	}
	else
		return 0;
}

void V_CalcSpectatorRefdef( struct ref_params_s * pparams )
{
	static vec3_t velocity( 0.0f, 0.0f, 0.0f );
	static int lastWeaponModelIndex = 0;
	static int lastViewModelIndex = 0;

	cl_entity_t *ent = gEngfuncs.GetEntityByIndex( g_iUser2 );

	pparams->onlyClientDraw = false;

	VectorCopy( pparams->simorg, v_sim_org );
	VectorCopy( pparams->cl_viewangles, v_cl_angles );
	VectorCopy( pparams->viewangles, v_angles );
	VectorCopy( pparams->vieworg, v_origin );

	if( ( g_iUser1 == OBS_IN_EYE || gHUD.m_Spectator.m_pip->value == INSET_IN_EYE ) && ent )
	{
		float timeDiff = ent->curstate.msg_time - ent->prevstate.msg_time;

		if( timeDiff > 0 )
		{
			vec3_t distance;
			VectorSubtract( ent->prevstate.origin, ent->curstate.origin, distance );
			VectorScale( distance, 1 / timeDiff, distance );

			velocity[0] = velocity[0] * 0.9f + distance[0] * 0.1f;
			velocity[1] = velocity[1] * 0.9f + distance[1] * 0.1f;
			velocity[2] = velocity[2] * 0.9f + distance[2] * 0.1f;

			VectorCopy( velocity, pparams->simvel );
		}

		if( gEngfuncs.IsSpectateOnly() )
		{
			V_GetInEyePos( g_iUser2, pparams->simorg, pparams->cl_viewangles );
			pparams->health = 1;

			cl_entity_t *gunModel = gEngfuncs.GetViewModel();

			if( lastWeaponModelIndex != ent->curstate.weaponmodel )
			{
				lastWeaponModelIndex = ent->curstate.weaponmodel;
				lastViewModelIndex = V_FindViewModelByWeaponModel( lastWeaponModelIndex );
				if( lastViewModelIndex )
				{
					gEngfuncs.pfnWeaponAnim( 0, 0 );
				}
				else
				{
					gunModel->model = NULL;
					lastWeaponModelIndex = lastViewModelIndex = 0;
				}
			}

			if( lastViewModelIndex )
			{
				gunModel->model = IEngineStudio.GetModelByIndex( lastViewModelIndex );
				gunModel->curstate.modelindex = lastViewModelIndex;
				gunModel->curstate.frame = 0;
				gunModel->curstate.colormap = 0; 
				gunModel->index = g_iUser2;
			}
			else
			{
				gunModel->model = NULL;
			}
		}
		else
		{
			VectorCopy( ent->angles, pparams->cl_viewangles );
			pparams->cl_viewangles[PITCH] *= -3.0f;
		}
	}

	v_frametime = pparams->frametime;

	if( pparams->nextView == 0 )
	{
		switch( g_iUser1 )
		{
			case OBS_CHASE_LOCKED:
				V_GetChasePos( g_iUser2, NULL, v_origin, v_angles );
				break;
			case OBS_CHASE_FREE:
				V_GetChasePos( g_iUser2, v_cl_angles, v_origin, v_angles );
				break;
			case OBS_ROAMING:
				VectorCopy( v_cl_angles, v_angles );
				VectorCopy( v_sim_org, v_origin );
				gHUD.m_Spectator.GetDirectorCamera(v_origin, v_angles);
				break;
			case OBS_IN_EYE:
				V_CalcNormalRefdef( pparams );
				break;
			case OBS_MAP_FREE:
				pparams->onlyClientDraw = true;
				V_GetMapFreePosition( v_cl_angles, v_origin, v_angles );
				break;
			case OBS_MAP_CHASE:
				pparams->onlyClientDraw = true;
				V_GetMapChasePosition( g_iUser2, v_cl_angles, v_origin, v_angles );
				break;
		}

		if( gHUD.m_Spectator.m_pip->value )
			pparams->nextView = 1;

		gHUD.m_Spectator.m_iDrawCycle = 0;
	}
	else
	{
		pparams->viewport[0] = XRES_HD( gHUD.m_Spectator.m_OverviewData.insetWindowX );
		pparams->viewport[1] = YRES_HD( gHUD.m_Spectator.m_OverviewData.insetWindowY );
		pparams->viewport[2] = XRES_HD( gHUD.m_Spectator.m_OverviewData.insetWindowWidth );
		pparams->viewport[3] = YRES_HD( gHUD.m_Spectator.m_OverviewData.insetWindowHeight );
		pparams->nextView = 0;

		switch( (int)gHUD.m_Spectator.m_pip->value )
		{
			case INSET_CHASE_FREE:
				V_GetChasePos( g_iUser2, v_cl_angles, v_origin, v_angles );
				break;
			case INSET_IN_EYE:
				V_CalcNormalRefdef( pparams );
				break;
			case INSET_MAP_FREE:
				pparams->onlyClientDraw = true;
				V_GetMapFreePosition( v_cl_angles, v_origin, v_angles );
				break;
			case INSET_MAP_CHASE:
				pparams->onlyClientDraw = true;
				if( g_iUser1 == OBS_ROAMING )
					V_GetMapChasePosition( 0, v_cl_angles, v_origin, v_angles );
				else
					V_GetMapChasePosition( g_iUser2, v_cl_angles, v_origin, v_angles );
				break;
		}

		gHUD.m_Spectator.m_iDrawCycle = 1;
	}

	VectorCopy( v_cl_angles, pparams->cl_viewangles );
	VectorCopy( v_angles, pparams->viewangles );
	VectorCopy( v_origin, pparams->vieworg );
}

void DLLEXPORT V_CalcRefdef( struct ref_params_s *pparams )
{
	g_bDeathCam = 0;	// lo vuelve a activar V_CalcNormalRefdef si corresponde
	if( pparams->intermission )
	{
		V_CalcIntermissionRefdef( pparams );	
	}
	else if( pparams->spectator || g_iUser1 )
	{
		V_CalcSpectatorRefdef( pparams );	
	}
	else if( !pparams->paused )
	{
		V_CalcNormalRefdef( pparams );
	}
}

void V_DropPunchAngle( float frametime, float *ev_punchangle )
{
	float len;
	
	len = VectorNormalize( ev_punchangle );
	len -= ( 10.0f + len * 0.5f ) * (float)frametime;
	len = Q_max( len, 0.0f );
	VectorScale( ev_punchangle, len, ev_punchangle );
}

void V_PunchAxis( int axis, float punch )
{
	g_ev_punchangle[axis] = punch;
}

/*
=============
V_Init
=============
*/
void V_Init( void )
{
	scr_ofsx = gEngfuncs.pfnRegisterVariable( "scr_ofsx","0", 0 );
	scr_ofsy = gEngfuncs.pfnRegisterVariable( "scr_ofsy","0", 0 );
	scr_ofsz = gEngfuncs.pfnRegisterVariable( "scr_ofsz","0", 0 );

	v_centermove = gEngfuncs.pfnRegisterVariable( "v_centermove", "0.15", 0 );
	v_centerspeed = gEngfuncs.pfnRegisterVariable( "v_centerspeed","500", 0 );

	cl_bobcycle = gEngfuncs.pfnRegisterVariable( "cl_bobcycle","0.8", 0 );
	cl_bob = gEngfuncs.pfnRegisterVariable( "cl_bob","0.01", FCVAR_ARCHIVE );
	cl_bobup = gEngfuncs.pfnRegisterVariable( "cl_bobup","0.5", 0 );
	cl_waterdist = gEngfuncs.pfnRegisterVariable( "cl_waterdist","4", 0 );
	cl_chasedist = gEngfuncs.pfnRegisterVariable( "cl_chasedist","112", 0 );

	// Registro de comandos personalizados con FCVAR_ARCHIVE (se guardan solos en config.cfg)
	cl_weapon_lag       = gEngfuncs.pfnRegisterVariable( "cl_weapon_lag", "1.0", FCVAR_ARCHIVE );
	cl_weapon_lag_pitch = gEngfuncs.pfnRegisterVariable( "cl_weapon_lag_pitch", "0.5", FCVAR_ARCHIVE );
	cl_weapon_strafe    = gEngfuncs.pfnRegisterVariable( "cl_weapon_strafe", "1.0", FCVAR_ARCHIVE );
	cl_weapon_jump      = gEngfuncs.pfnRegisterVariable( "cl_weapon_jump", "1.0", FCVAR_ARCHIVE );
	cl_weapon_walkbob   = gEngfuncs.pfnRegisterVariable( "cl_weapon_walkbob", "1.0", FCVAR_ARCHIVE );
	cl_cam_tilt         = gEngfuncs.pfnRegisterVariable( "cl_cam_tilt", "1.0", FCVAR_ARCHIVE );

	// Registro de variables y comandos de apuntado (Iron Sight) y sprint
	cl_ironsight_fov   = gEngfuncs.pfnRegisterVariable( "cl_ironsight_fov", "85", FCVAR_ARCHIVE );
	cl_sprint_fov      = gEngfuncs.pfnRegisterVariable( "cl_sprint_fov", "104", FCVAR_ARCHIVE );
	cl_ironsight_speed = gEngfuncs.pfnRegisterVariable( "cl_ironsight_speed", "10.0", FCVAR_ARCHIVE );
	cl_ironsight_x     = gEngfuncs.pfnRegisterVariable( "cl_ironsight_x", "0.0", 0 );
	cl_ironsight_y     = gEngfuncs.pfnRegisterVariable( "cl_ironsight_y", "0.0", 0 );
	cl_ironsight_z     = gEngfuncs.pfnRegisterVariable( "cl_ironsight_z", "0.0", 0 );
	cl_ironsight_keep  = gEngfuncs.pfnRegisterVariable( "cl_ironsight_keep", "1", FCVAR_ARCHIVE );
	cl_ironsight_calm  = gEngfuncs.pfnRegisterVariable( "cl_ironsight_calm", "0.2", FCVAR_ARCHIVE );
	cl_tpaim           = gEngfuncs.pfnRegisterVariable( "cl_tpaim", "1", FCVAR_ARCHIVE );
	cl_tpaim_dist      = gEngfuncs.pfnRegisterVariable( "cl_tpaim_dist", "55", FCVAR_ARCHIVE );
	cl_tpaim_x         = gEngfuncs.pfnRegisterVariable( "cl_tpaim_x", "18", FCVAR_ARCHIVE );
	cl_tpaim_z         = gEngfuncs.pfnRegisterVariable( "cl_tpaim_z", "4", FCVAR_ARCHIVE );

	// Camara de muerte en tercera persona
	cl_deathcam        = gEngfuncs.pfnRegisterVariable( "cl_deathcam", "1", FCVAR_ARCHIVE );
	cl_deathcam_dist   = gEngfuncs.pfnRegisterVariable( "cl_deathcam_dist", "110", FCVAR_ARCHIVE );
	cl_deathcam_pitch  = gEngfuncs.pfnRegisterVariable( "cl_deathcam_pitch", "25", FCVAR_ARCHIVE );
	cl_deathcam_speed  = gEngfuncs.pfnRegisterVariable( "cl_deathcam_speed", "12", FCVAR_ARCHIVE );
	cl_deathcam_side   = gEngfuncs.pfnRegisterVariable( "cl_deathcam_side", "140", FCVAR_ARCHIVE );

	// Giro rapido 180° estilo CS:GO / PS3
	cl_spin180_time    = gEngfuncs.pfnRegisterVariable( "cl_spin180_time", "0.18", FCVAR_ARCHIVE );

	gEngfuncs.pfnAddCommand( "_mira_toggle", Cmd_MiraToggle );
	gEngfuncs.pfnAddCommand( "_sprint_on", Cmd_SprintStart );
	gEngfuncs.pfnAddCommand( "_sprint_off", Cmd_SprintStop );
	gEngfuncs.pfnAddCommand( "_respawncam", Cmd_RespawnCam );
	gEngfuncs.pfnAddCommand( "_contra_cancel_aim", Cmd_ContraCancelAim );
	gEngfuncs.pfnAddCommand( "_tp_shoulder_swap", Cmd_TPShoulderSwap );
	gEngfuncs.pfnAddCommand( "_legs_kick", Cmd_LegsKick );
	gEngfuncs.pfnAddCommand( "_player_slide", Cmd_LegsSlide );
	gEngfuncs.pfnAddCommand( "_dance_state", Cmd_DanceState );
	gEngfuncs.pfnAddCommand( "_glock_silencer", Cmd_GlockSilencer );
	gEngfuncs.pfnAddCommand( "_glock_silencer_busy", Cmd_GlockSilencerBusy );
	gEngfuncs.pfnAddCommand( "spin180", Cmd_Spin180 );
	gEngfuncs.pfnAddCommand( "+spin180", Cmd_Spin180 );
	gEngfuncs.pfnAddCommand( "-spin180", Cmd_Spin180Up );
}