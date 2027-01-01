/***
*
*	Copyright (c) 1996-2002, Valve LLC. All rights reserved.
*	
*	This product contains software technology licensed from Id 
*	Software, Inc. ("Id Technology").  Id Technology (c) 1996 Id Software, Inc. 
*	All Rights Reserved.
*
*   Use, distribution, and modification of this source code and/or resulting
*   object code is restricted to non-commercial enhancements to products from
*   Valve LLC.  All other use, distribution, or modification is prohibited
*   without written permission from Valve LLC.
*
****/
/*

===== player.cpp ========================================================

  functions dealing with the player

*/

#include "extdll.h"
#include "util.h"

#include "cbase.h"
#include "player.h"
#include "trains.h"
#include "nodes.h"
#include "weapons.h"
#include "soundent.h"
#include "monsters.h"
#include "shake.h"
#include "decals.h"
#include "gamerules.h"
#include "game.h"
#include "pm_shared.h"
#include "hltv.h"
#include "studio.h"

// #define DUCKFIX

extern DLL_GLOBAL ULONG g_ulModelIndexPlayer;
extern DLL_GLOBAL BOOL g_fGameOver;
extern DLL_GLOBAL BOOL g_fDrawLines;
int gEvilImpulse101;
extern DLL_GLOBAL int g_iSkillLevel, gDisplayTitle;

BOOL gInitHUD = TRUE;

extern void CopyToBodyQue( entvars_t *pev);
extern void respawn( entvars_t *pev, BOOL fCopyCorpse );
extern Vector VecBModelOrigin( entvars_t *pevBModel );
extern edict_t *EntSelectSpawnPoint( CBaseEntity *pPlayer );

// the world node graph
extern CGraph WorldGraph;

#define TRAIN_ACTIVE		0x80
#define TRAIN_NEW		0xc0
#define TRAIN_OFF		0x00
#define TRAIN_NEUTRAL		0x01
#define TRAIN_SLOW		0x02
#define TRAIN_MEDIUM		0x03
#define TRAIN_FAST		0x04
#define TRAIN_BACK		0x05

#define	FLASH_DRAIN_TIME	 3.0f // 100 units * 3.0s = 300s (5 minutos)
#define	FLASH_CHARGE_TIME	 0.4f // 100 units * 0.4s = 40s de recarga (0.2f = 20s)

// ---------------------------------------------------------------------------
// Cambio de arma con animacion de guardado. El estado es POR JUGADOR (antes era
// global: con 2 o mas jugadores se perdian los cambios y se bloqueaban disparos).
// ---------------------------------------------------------------------------
extern int LookupViewModelSequence( const char *szModel, const char *szLabel );
#define SWITCH_HOLSTER_TIME 0.65f
static CBasePlayerItem *g_pPendingSwitchItem[33];
static float g_flPendingSwitchTime[33];

static int PendingSwitchSlot( CBasePlayer *pPlayer )
{
	int i = pPlayer->entindex();
	if( i < 0 || i >= 33 )
		i = 0;
	return i;
}

static void ClearPendingSwitch( CBasePlayer *pPlayer )
{
	int i = PendingSwitchSlot( pPlayer );
	g_pPendingSwitchItem[i] = NULL;
	g_flPendingSwitchTime[i] = 0.0f;
}
// ---------------------------------------------------------------------------
// Supercorrer con consumo de armadura HEV + regeneracion lenta con poca vida
// ---------------------------------------------------------------------------
#define SPRINT_SPEED_SUIT          450.0f
#define SPRINT_SPEED_NOSUIT        335.0f
#define AIM_WALK_SPEED             250.0f  // velocidad normal fija al apuntar (ni lento ni sprint)
#define SPRINT_ARMOR_DRAIN_RATE    3.0f    // armadura gastada por segundo al correr
#define REGEN_HEALTH_THRESHOLD     0.30f   // activa regeneracion si vida < 30% (75 de 250)
#define REGEN_DAMAGE_DELAY         4.0f    // espera 4 seg sin recibir dano
#define REGEN_TICK_INTERVAL        0.85f   // +1 HP cada 0.85 seg (poquito a poquito)

static BOOL  g_bPlayerSprinting[33];
static BOOL  g_bPlayerAiming[33];
static BOOL  g_bPlayerRegening[33];
static float g_flSprintArmorCarry[33];
static float g_flPlayerNextBreathe[33];
static BOOL  g_bPlayerWasLowHP[33];
static float g_flPlayerNextHeartbeat[33];
static BOOL  g_bPlayerHeartbeat[33];
static float g_flSprintLastTick[33];
static float g_flPlayerLastDamage[33];
static float g_flPlayerNextRegen[33];
static float g_flRespawnUnfreezeTime[33];

void Player_SetSprinting( CBasePlayer *pPlayer, BOOL bSprinting )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( bSprinting && g_bPlayerAiming[slot] )
		g_bPlayerAiming[slot] = FALSE;

	g_bPlayerSprinting[slot] = bSprinting;
	if( bSprinting )
		g_flSprintLastTick[slot] = gpGlobals->time;
	else
		pPlayer->pev->maxspeed = 0.0f;
}
BOOL Player_IsSprinting( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return FALSE;

	return g_bPlayerSprinting[ PendingSwitchSlot( pPlayer ) ];
}
void Player_SetAiming( CBasePlayer *pPlayer, BOOL bAiming )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	g_bPlayerAiming[slot] = bAiming;
	if( bAiming )
	{
		g_bPlayerSprinting[slot] = FALSE;
		pPlayer->pev->maxspeed = AIM_WALK_SPEED;
	}
	else if( !g_bPlayerSprinting[slot] )
	{
		pPlayer->pev->maxspeed = 0.0f;
	}

	if( pPlayer->m_pActiveItem && pPlayer->m_pActiveItem->m_iId == WEAPON_PYTHON )
	{
		CBasePlayerWeapon *pWeap = (CBasePlayerWeapon *)pPlayer->m_pActiveItem->GetWeaponPtr();
		if( pWeap && !pWeap->m_fInReload && pWeap->m_flNextPrimaryAttack <= UTIL_WeaponTimeBase() )
			pWeap->m_flTimeWeaponIdle = UTIL_WeaponTimeBase();
	}
}
BOOL Player_IsAiming( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return FALSE;

	return g_bPlayerAiming[ PendingSwitchSlot( pPlayer ) ];
}

// ---------------------------------------------------------------------------
// Contraataque instantaneo con palanca (+contrattack)
// ---------------------------------------------------------------------------
#define COUNTER_WINDOW_TIME     2.0f
#define COUNTER_COOLDOWN_TIME   10.0f
#define COUNTER_DETECT_RADIUS   150.0f
#define COUNTER_HIT_RADIUS      150.0f
#define COUNTER_DAMAGE          650.0f
#define COUNTER_SEQ_CONTRATTACK 9

static BOOL  g_bContraBtnShown[33];
static float g_flContraWindowEnd[33];
static float g_flContraCooldownEnd[33];
static BOOL  g_bContraActive[33];
static float g_flContraEndTime[33];
static CBasePlayerItem *g_pContraPrevWeapon[33];

static float Player_GetCrowbarSeqDuration( int iSeq, float flFallback )
{
	static bool s_bLoaded = false;
	static float s_flDurations[32];

	if( !s_bLoaded )
	{
		s_bLoaded = true;
		for( int i = 0; i < 32; i++ )
			s_flDurations[i] = 0.0f;

		int iLen = 0;
		byte *pFile = LOAD_FILE_FOR_ME( "models/v_crowbar.mdl", &iLen );
		if( pFile )
		{
			if( iLen >= (int)sizeof( studiohdr_t ) )
			{
				studiohdr_t *phdr = (studiohdr_t *)pFile;
				if( memcmp( pFile, "IDST", 4 ) == 0 && phdr->numseq > 0 && phdr->seqindex > 0 &&
				    phdr->seqindex + phdr->numseq * (int)sizeof( mstudioseqdesc_t ) <= iLen )
				{
					mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( pFile + phdr->seqindex );
					int count = ( phdr->numseq < 32 ) ? phdr->numseq : 32;
					for( int i = 0; i < count; i++ )
					{
						if( pseq[i].fps > 0.0f && pseq[i].numframes > 1 )
							s_flDurations[i] = (float)( pseq[i].numframes - 1 ) / pseq[i].fps;
					}
				}
			}
			FREE_FILE( pFile );
		}
	}

	if( iSeq >= 0 && iSeq < 32 && s_flDurations[iSeq] > 0.05f )
		return s_flDurations[iSeq];

	return flFallback;
}
static void Player_ShowContraHud( CBasePlayer *pPlayer, const char *pszText, float flHoldTime, int r, int g, int b )
{
	if( !pPlayer || !pszText )
		return;

	hudtextparms_t textparms;
	memset( &textparms, 0, sizeof( textparms ) );
	textparms.x = -1.0f;
	textparms.y = 0.62f;
	textparms.effect = 0;
	textparms.r1 = r; textparms.g1 = g; textparms.b1 = b; textparms.a1 = 255;
	textparms.r2 = 255; textparms.g2 = 255; textparms.b2 = 255; textparms.a2 = 255;
	textparms.fadeinTime = 0.04f;
	textparms.fadeoutTime = 0.25f;
	textparms.holdTime = flHoldTime;
	textparms.fxTime = 0.2f;
	textparms.channel = 3;
	UTIL_HudMessage( pPlayer, textparms, pszText );
}
static void ResetCounterAttack( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_bContraBtnShown[slot] )
		CLIENT_COMMAND( pPlayer->edict(), "_contra_btn_hide\n" );

	g_bContraBtnShown[slot] = FALSE;
	g_flContraWindowEnd[slot] = 0.0f;
	g_flContraCooldownEnd[slot] = 0.0f;
	g_bContraActive[slot] = FALSE;
	g_flContraEndTime[slot] = 0.0f;
	g_pContraPrevWeapon[slot] = NULL;
}
static BOOL PlayerOwnsItem( CBasePlayer *pPlayer, CBasePlayerItem *pItem );
static void UpdateCounterAttack( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	float flNow = gpGlobals->time;

	if( g_bContraBtnShown[slot] && flNow >= g_flContraWindowEnd[slot] )
	{
		g_bContraBtnShown[slot] = FALSE;
		g_flContraWindowEnd[slot] = 0.0f;
		g_flContraCooldownEnd[slot] = flNow + COUNTER_COOLDOWN_TIME;
		CLIENT_COMMAND( pPlayer->edict(), "_contra_btn_hide\n" );
	}

	if( g_bContraActive[slot] && flNow >= g_flContraEndTime[slot] )
	{
		CBasePlayerItem *pPrev = g_pContraPrevWeapon[slot];
		g_bContraActive[slot] = FALSE;
		g_flContraEndTime[slot] = 0.0f;
		g_pContraPrevWeapon[slot] = NULL;

		if( pPrev && PlayerOwnsItem( pPlayer, pPrev ) && pPrev->CanDeploy() )
		{
			pPlayer->m_pActiveItem = pPrev;
			pPrev->pev->oldbuttons = 1;
			pPrev->Deploy();
			pPrev->pev->oldbuttons = 0;
			pPrev->UpdateItemInfo();
		}
		else
		{
			pPlayer->pev->viewmodel = 0;
			pPlayer->pev->weaponmodel = 0;
		}
	}
}

static void Player_TryTriggerCounter( CBasePlayer *pPlayer, entvars_t *pevInflictor, entvars_t *pevAttacker )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_bContraActive[slot] || g_bContraBtnShown[slot] )
		return;

	if( gpGlobals->time < g_flContraCooldownEnd[slot] )
		return;

	if( !pPlayer->HasPlayerItemFromID( WEAPON_CROWBAR ) )
		return;

	if( !pPlayer->m_pActiveItem || pPlayer->m_pActiveItem->m_iId == WEAPON_CROWBAR )
		return;

	CBaseEntity *pAttacker = pevAttacker ? CBaseEntity::Instance( pevAttacker ) : NULL;
	if( !pAttacker && pevInflictor )
		pAttacker = CBaseEntity::Instance( pevInflictor );

	if( !pAttacker || pAttacker == pPlayer )
		return;

	if( !pAttacker->MyMonsterPointer() || !pAttacker->IsAlive() || pAttacker->pev->takedamage == DAMAGE_NO )
		return;

	if( ( pAttacker->Center() - pPlayer->Center() ).Length() > COUNTER_DETECT_RADIUS )
		return;

	g_bContraBtnShown[slot] = TRUE;
	g_flContraWindowEnd[slot] = gpGlobals->time + COUNTER_WINDOW_TIME;
	CLIENT_COMMAND( pPlayer->edict(), "_contra_btn_show\n" );
	EMIT_SOUND_DYN( ENT( pPlayer->pev ), CHAN_STATIC, "misc/contra_alerta.wav", 1.0f, ATTN_NONE, 0, PITCH_NORM );
	Player_ShowContraHud( pPlayer, "CONTRATACA YA!", 2.0f, 255, 210, 40 );
}

void Player_DoCounterAttack( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( !g_bContraBtnShown[slot] || g_bContraActive[slot] )
		return;

	if( gpGlobals->time >= g_flContraWindowEnd[slot] )
	{
		g_bContraBtnShown[slot] = FALSE;
		g_flContraWindowEnd[slot] = 0.0f;
		g_flContraCooldownEnd[slot] = gpGlobals->time + COUNTER_COOLDOWN_TIME;
		CLIENT_COMMAND( pPlayer->edict(), "_contra_btn_hide\n" );
		Player_ShowContraHud( pPlayer, "Fail :V", 3.0f, 255, 60, 60 );
		return;
	}

	if( !pPlayer->HasPlayerItemFromID( WEAPON_CROWBAR ) )
		return;

	if( !pPlayer->m_pActiveItem || pPlayer->m_pActiveItem->m_iId == WEAPON_CROWBAR )
		return;

	g_bContraBtnShown[slot] = FALSE;
	g_flContraWindowEnd[slot] = 0.0f;
	g_flContraCooldownEnd[slot] = gpGlobals->time + COUNTER_COOLDOWN_TIME;
	g_bPlayerAiming[slot] = FALSE;
	g_bPlayerSprinting[slot] = FALSE;
	pPlayer->pev->maxspeed = 0.0f;
	CLIENT_COMMAND( pPlayer->edict(), "_contra_btn_hide\n" );
	CLIENT_COMMAND( pPlayer->edict(), "_contra_cancel_aim\n" );

	ClearPendingSwitch( pPlayer );

	CBasePlayerItem *pPrev = pPlayer->m_pActiveItem;
	g_pContraPrevWeapon[slot] = pPrev;
	pPrev->Holster();
	pPlayer->m_pActiveItem = NULL;

	pPlayer->pev->viewmodel = MAKE_STRING( "models/v_crowbar.mdl" );
	pPlayer->pev->weaponmodel = MAKE_STRING( "models/p_crowbar.mdl" );
	pPlayer->pev->weaponanim = COUNTER_SEQ_CONTRATTACK;

	MESSAGE_BEGIN( MSG_ONE, SVC_WEAPONANIM, NULL, pPlayer->pev );
		WRITE_BYTE( COUNTER_SEQ_CONTRATTACK );
		WRITE_BYTE( 0 );
	MESSAGE_END();

	pPlayer->SetAnimation( PLAYER_ATTACK1 );
	EMIT_SOUND_DYN( ENT( pPlayer->pev ), CHAN_WEAPON, "weapons/Crowbar/contrattack.wav", 1.0f, ATTN_NORM, 0, PITCH_NORM );

	// Sacudida de camara estilo ataque rapido
	UTIL_ScreenShake( pPlayer->pev->origin, 10.0f, 150.0f, 0.35f, 64.0f );
	pPlayer->pev->punchangle.x -= 6.0f;
	pPlayer->pev->punchangle.z += 4.0f;

	// Golpea al NPC vivo mas cercano dentro del radio, sin depender de donde mires
	CBaseEntity *pTarget = NULL;
	CBaseEntity *pSearch = NULL;
	float flBestDist = COUNTER_HIT_RADIUS + 1.0f;

	while( ( pSearch = UTIL_FindEntityInSphere( pSearch, pPlayer->Center(), COUNTER_HIT_RADIUS ) ) != NULL )
	{
		if( pSearch == pPlayer )
			continue;
		if( !pSearch->MyMonsterPointer() || !pSearch->IsAlive() || pSearch->pev->takedamage == DAMAGE_NO )
			continue;

		float flDist = ( pSearch->Center() - pPlayer->Center() ).Length();
		if( flDist < flBestDist )
		{
			flBestDist = flDist;
			pTarget = pSearch;
		}
	}

    if( pTarget )
	{
		Vector vecDir = ( pTarget->Center() - pPlayer->Center() );
		if( vecDir.Length() > 0.01f )
			vecDir = vecDir.Normalize();
		else
			vecDir = gpGlobals->v_forward;

		SpawnBlood( pTarget->Center(), pTarget->BloodColor(), COUNTER_DAMAGE );
		pTarget->TakeDamage( pPlayer->pev, pPlayer->pev, COUNTER_DAMAGE, DMG_CLUB );

		if( pTarget->IsAlive() || pTarget->pev->movetype == MOVETYPE_STEP || pTarget->pev->movetype == MOVETYPE_WALK )
			pTarget->pev->velocity = pTarget->pev->velocity + vecDir * 350.0f + Vector( 0.0f, 0.0f, 140.0f );

		EMIT_SOUND_DYN( ENT( pPlayer->pev ), CHAN_ITEM, "weapons/cbar_hitbod1.wav", 1.0f, ATTN_NORM, 0, PITCH_NORM );
		Player_ShowContraHud( pPlayer, "Good", 1.8f, 80, 255, 100 );
	}
	else
	{
		Player_ShowContraHud( pPlayer, "Fail :V", 3.0f, 255, 60, 60 );
	}

	float flDur = Player_GetCrowbarSeqDuration( COUNTER_SEQ_CONTRATTACK, 0.55f );
	g_bContraActive[slot] = TRUE;
	g_flContraEndTime[slot] = gpGlobals->time + flDur;
	pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + flDur;
}
// ---------------------------------------------------------------------------
// Inmortalidad al reaparecer (10s), Escudo (+escudo 5s / recarga 60s) y Ahogamiento
// ---------------------------------------------------------------------------
#define IMMORTAL_DURATION		10.0f
#define SHIELD_DURATION			5.0f
#define SHIELD_COOLDOWN			60.0f
#define DROWN_BLUR_WARN_TIME	18.78f
#define DROWN_ANIM_START_TIME	19.60f
#define DROWN_DEATH_TIME		21.00f

static BOOL  g_bImmortalPending[33];
static float g_flImmortalEndTime[33];
static int   g_iImmortalLastSec[33];
static BOOL  g_bImmortalFlash[33];
static float g_flImmortalFlashNext[33];

static float g_flShieldEndTime[33];
static float g_flShieldCooldownEnd[33];
static BOOL  g_bShieldBtnShown[33];
static int   g_iShieldLastSec[33];

static BOOL  g_bDrownSoundPlaying[33];
static float g_flDrownStartTime[33];
static BOOL  g_bDrownWarnBlurSent[33];
static BOOL  g_bDrownAnimActive[33];
static float g_flDrownAnimStart[33];
static float g_flDrownNextPain[33];
static BOOL  g_bDiedDrowned[33];

static void Player_ShowTopHud( CBasePlayer *pPlayer, int iChannel, float flY, const char *pszText, float flHold, int r, int g, int b )
{
	if( !pPlayer || !pszText )
		return;

	hudtextparms_t textparms;
	memset( &textparms, 0, sizeof( textparms ) );
	textparms.x = -1.0f;
	textparms.y = flY;
	textparms.effect = 0;
	textparms.r1 = r; textparms.g1 = g; textparms.b1 = b; textparms.a1 = 255;
	textparms.r2 = 255; textparms.g2 = 255; textparms.b2 = 255; textparms.a2 = 255;
	textparms.fadeinTime = 0.02f;
	textparms.fadeoutTime = 0.15f;
	textparms.holdTime = flHold;
	textparms.fxTime = 0.1f;
	textparms.channel = iChannel;
	UTIL_HudMessage( pPlayer, textparms, pszText );
}

static void StopDrownSequence( CBasePlayer *pPlayer, BOOL bResetBlur )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_bDrownSoundPlaying[slot] )
	{
		STOP_SOUND( ENT( pPlayer->pev ), CHAN_STREAM, "player/gordon/sonic_drown.wav" );
		g_bDrownSoundPlaying[slot] = FALSE;
	}
	if( g_bDrownAnimActive[slot] )
	{
		CLIENT_COMMAND( pPlayer->edict(), "_drown_anim_stop\n" );
		g_bDrownAnimActive[slot] = FALSE;
	}
	if( bResetBlur && ( g_bDrownWarnBlurSent[slot] || g_bDrownAnimActive[slot] ) )
	{
		CLIENT_COMMAND( pPlayer->edict(), "cl_hloe_screen_blur 0\n" );
	}
	g_bDrownWarnBlurSent[slot] = FALSE;
	g_flDrownStartTime[slot] = 0.0f;
	g_flDrownAnimStart[slot] = 0.0f;
	g_flDrownNextPain[slot] = 0.0f;
}

static void StartDrownDeathAnim( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_bDrownAnimActive[slot] )
		return;

	g_bDrownAnimActive[slot] = TRUE;
	g_flDrownAnimStart[slot] = gpGlobals->time;
	CLIENT_COMMAND( pPlayer->edict(), "_drown_anim_start\n" );
	CLIENT_COMMAND( pPlayer->edict(), "cl_hloe_screen_blur 8\n" );
	UTIL_ScreenFade( pPlayer, Vector( 0, 0, 0 ), 1.40f, 5.0f, 255, FFADE_OUT | FFADE_STAYOUT );
}

static void StartImmortalCountdown( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	g_bImmortalPending[slot] = FALSE;
	g_flImmortalEndTime[slot] = gpGlobals->time + IMMORTAL_DURATION;
	g_iImmortalLastSec[slot] = 0;
	g_bImmortalFlash[slot] = FALSE;
	g_flImmortalFlashNext[slot] = gpGlobals->time;
}

void Player_ActivateShield( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( gpGlobals->time < g_flShieldCooldownEnd[slot] )
		return;

	g_flShieldEndTime[slot] = gpGlobals->time + SHIELD_DURATION;
	g_flShieldCooldownEnd[slot] = gpGlobals->time + SHIELD_COOLDOWN;
	g_iShieldLastSec[slot] = 0;

	CLIENT_COMMAND( pPlayer->edict(), "_shield_btn_hide\n" );
	CLIENT_COMMAND( pPlayer->edict(), "touch_hide shield\n" );
	g_bShieldBtnShown[slot] = FALSE;
}

void Player_OnRespawnCamDone( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	g_flRespawnUnfreezeTime[slot] = 0.0f;
	pPlayer->EnableControl( TRUE );
	pPlayer->m_flNextAttack = UTIL_WeaponTimeBase();

	if( g_bImmortalPending[slot] )
		StartImmortalCountdown( pPlayer );
}

void Player_OnCheckpointRespawn( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_flRespawnUnfreezeTime[slot] > gpGlobals->time + 3.00f )
		return;

	g_flRespawnUnfreezeTime[slot] = gpGlobals->time + 3.00f;
	g_bImmortalPending[slot] = TRUE;
	pPlayer->EnableControl( FALSE );
	pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + 3.00f;
}

// ==========================================
// PATADA (1P/3P + HEV + COUNTER) + ANIMACIONES 3P
// ==========================================
#define KICK_COOLDOWN_MISS    1.0f
#define KICK_COOLDOWN_HIT     1.0f
#define KICK_DMG_NORMAL       150.0f
#define KICK_DMG_BATTERY      280.0f
#define KICK_BATTERY_COST     10.0f
#define KICK_DOWN_PITCH        38.0f   // >  38 = mirando bien abajo (kickdown)

enum
{
	TP_ANIM_NONE = 0,
	TP_ANIM_KICK,
	TP_ANIM_KICKDOWN,
	TP_ANIM_JUMP_NORMAL,
	TP_ANIM_SPINLOOP,
	TP_ANIM_LJ_START,
	TP_ANIM_LJ_LOOP1,
	TP_ANIM_LJ_LAND1,
	TP_ANIM_LJ_LOOP2,
	TP_ANIM_LJ_ATERSPIN,
	TP_ANIM_LAND_FIN,
	TP_ANIM_SLIDE,
	TP_ANIM_DANCE
};

static float g_flKickCooldownEnd[33];
static float g_flKickMsgCooldown[33];
static int   g_iTPAnimState[33];
static float g_flTPAnimEnd[33];
static float g_flTPJumpGraceUntil[33];
static BOOL  g_bTPLeftGround[33];

static float Player_GetModelSeqDuration( const char *szModel, int iSeq, float flFallback );

static int   g_iSilencerState[33];     // 0 = idle, 1 = poniendo silenciador, 2 = quitando (holster -> 1s -> draw)
static float g_flSilencerStepTime[33];

static void Player_ResetSilencer( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;
	int slot = PendingSwitchSlot( pPlayer );
	g_iSilencerState[slot] = 0;
	g_flSilencerStepTime[slot] = 0.0f;
	CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer 0\n" );
	CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer_busy 0\n" );
}

static void Player_SendRawWeaponAnim( CBasePlayer *pPlayer, int iAnim, int iBody )
{
	if( !pPlayer )
		return;
	pPlayer->pev->weaponanim = iAnim;
	MESSAGE_BEGIN( MSG_ONE, SVC_WEAPONANIM, NULL, pPlayer->pev );
		WRITE_BYTE( iAnim );
		WRITE_BYTE( iBody );
	MESSAGE_END();
}

BOOL Player_IsSilencerBusy( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return FALSE;
	int slot = PendingSwitchSlot( pPlayer );
	return ( g_iSilencerState[slot] != 0 ) ? TRUE : FALSE;
}

static void Player_StartTPSeq( CBasePlayer *pPlayer, int iState, const char *szSeq, int iFallbackSeq, float flDuration, BOOL bNoAutoEnd );
static CBasePlayerItem *g_pSwimSavedItem[33];
static BOOL  g_bSwimAutoHolstered[33];
static BOOL  g_bSlideActive[33];
static float g_flSlideStart[33];
static float g_flSlideEnd[33];
static BOOL  g_bDanceActive[33];
static float g_flDanceStart[33];
static float g_flDanceNextSnd[33];
#define DANCE_MOVE_SPEED 65.0f
#define DANCE_GRACE_TIME 0.30f

void Player_StopDance( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;
	int slot = PendingSwitchSlot( pPlayer );
	if( !g_bDanceActive[slot] )
		return;
	g_bDanceActive[slot] = FALSE;
	g_flDanceStart[slot] = 0.0f;
	g_flDanceNextSnd[slot] = 0.0f;
	if( g_iTPAnimState[slot] == TP_ANIM_DANCE )
		g_iTPAnimState[slot] = TP_ANIM_NONE;
	if( !g_bPlayerAiming[slot] && !g_bPlayerSprinting[slot] )
		pPlayer->pev->maxspeed = 0.0f;
	STOP_SOUND( ENT( pPlayer->pev ), CHAN_STREAM, "misc/gangnam_style.wav" );
	CLIENT_COMMAND( pPlayer->edict(), "_dance_state 0\n" );
}

void Player_ToggleDance( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO )
		return;
	int slot = PendingSwitchSlot( pPlayer );
	if( g_bDanceActive[slot] )
	{
		Player_StopDance( pPlayer );
		return;
	}
	if( pPlayer->pev->waterlevel >= 2 || g_bSlideActive[slot] )
		return;

	g_bPlayerSprinting[slot] = FALSE;
	g_bPlayerAiming[slot] = FALSE;
	g_bDanceActive[slot] = TRUE;
	g_flDanceStart[slot] = gpGlobals->time;
	g_flDanceNextSnd[slot] = gpGlobals->time + 0.25f;
	pPlayer->pev->maxspeed = DANCE_MOVE_SPEED;

	int iDanceSeq = pPlayer->LookupSequence( "gangnam_style" );
	if( iDanceSeq < 0 ) iDanceSeq = 86;
	Player_StartTPSeq( pPlayer, TP_ANIM_DANCE, "gangnam_style", iDanceSeq, 0.0f, TRUE );
	STOP_SOUND( ENT( pPlayer->pev ), CHAN_STREAM, "misc/gangnam_style.wav" );
	EMIT_SOUND( ENT( pPlayer->pev ), CHAN_STREAM, "misc/gangnam_style.wav", 1.0f, ATTN_NONE );
	CLIENT_COMMAND( pPlayer->edict(), "_dance_state 1\n" );
}

static void Player_UpdateDance( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;
	int slot = PendingSwitchSlot( pPlayer );
	if( !g_bDanceActive[slot] )
		return;

	float flNow = gpGlobals->time;
	if( flNow < g_flDanceStart[slot] - 1.0f )
	{
		Player_StopDance( pPlayer );
		return;
	}

	if( !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO || pPlayer->pev->waterlevel >= 2 )
	{
		Player_StopDance( pPlayer );
		return;
	}

	if( ( flNow - g_flDanceStart[slot] ) >= DANCE_GRACE_TIME )
	{
		const int cancelMask = ( IN_ATTACK | IN_ATTACK2 | IN_JUMP | IN_DUCK | IN_USE | IN_RELOAD );
		if( pPlayer->pev->button & cancelMask )
		{
			Player_StopDance( pPlayer );
			return;
		}
	}

	g_bPlayerSprinting[slot] = FALSE;
	g_bPlayerAiming[slot] = FALSE;
	pPlayer->pev->maxspeed = DANCE_MOVE_SPEED;

	if( flNow >= g_flDanceNextSnd[slot] )
	{
		g_flDanceNextSnd[slot] = flNow + 0.25f;
		EMIT_SOUND( ENT( pPlayer->pev ), CHAN_STREAM, "misc/gangnam_style.wav", 1.0f, ATTN_NONE );
	}

	if( g_iTPAnimState[slot] != TP_ANIM_DANCE )
	{
		int iDanceSeq = pPlayer->LookupSequence( "gangnam_style" );
		if( iDanceSeq < 0 ) iDanceSeq = 86;
		Player_StartTPSeq( pPlayer, TP_ANIM_DANCE, "gangnam_style", iDanceSeq, 0.0f, TRUE );
	}
}

void Player_ToggleHelmet( CBasePlayer *pPlayer, const char *pszArg )
{
	if( !pPlayer )
		return;
	int iNewBody = ( pPlayer->pev->body ? 0 : 1 );
	if( pszArg && pszArg[0] )
	{
		if( pszArg[0] == '1' || !stricmp( pszArg, "on" ) )
			iNewBody = 1;
		else if( pszArg[0] == '0' || !stricmp( pszArg, "off" ) )
			iNewBody = 0;
	}
	pPlayer->pev->body = iNewBody;
	ClientPrint( pPlayer->pev, HUD_PRINTCONSOLE, iNewBody ? "[helmet] Casco ACTIVADO (body=1)\n" : "[helmet] Casco DESACTIVADO (body=0)\n" );
}
static float g_flSlideCooldownEnd[33];
static BOOL  g_bPrevDuckBtn[33];
static Vector g_vecSlideDir[33];

#define SLIDE_DURATION      0.90f
#define SLIDE_SPEED_START   460.0f
#define SLIDE_SPEED_END     115.0f
#define SLIDE_COOLDOWN      1.10f

static BOOL Player_IsWeaponBlockedUnderwater( int iId )
{
	switch( iId )
	{
	case WEAPON_MP5:
	case WEAPON_SHOTGUN:
	case WEAPON_PYTHON:
	case WEAPON_GAUSS:
	case WEAPON_EGON:
		return TRUE;
	default:
		return FALSE;
	}
}

BOOL Player_IsSliding( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return FALSE;
	int slot = PendingSwitchSlot( pPlayer );
	return ( g_bSlideActive[slot] && gpGlobals->time < g_flSlideEnd[slot] ) ? TRUE : FALSE;
}

static void Player_UpdateUnderwaterWeapons( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( pPlayer->pev->waterlevel >= 3 )
	{
		if( pPlayer->m_pActiveItem && Player_IsWeaponBlockedUnderwater( pPlayer->m_pActiveItem->m_iId ) )
		{
			CBasePlayerItem *pOld = pPlayer->m_pActiveItem;
			g_pSwimSavedItem[slot] = pOld;
			g_bSwimAutoHolstered[slot] = TRUE;
			ClearPendingSwitch( pPlayer );
			pPlayer->m_pLastItem = pOld;
			pOld->Holster();
			pPlayer->m_pActiveItem = NULL;
			pPlayer->pev->viewmodel = 0;
			pPlayer->pev->weaponmodel = 0;
			pPlayer->m_flNextAttack = UTIL_WeaponTimeBase();
			extern int gmsgCurWeapon;
			MESSAGE_BEGIN( MSG_ONE, gmsgCurWeapon, NULL, pPlayer->pev );
				WRITE_BYTE( 0 );
				WRITE_BYTE( 0 );
				WRITE_BYTE( 0 );
			MESSAGE_END();
		}
	}
	else if( g_bSwimAutoHolstered[slot] )
	{
		g_bSwimAutoHolstered[slot] = FALSE;
		CBasePlayerItem *pRestore = g_pSwimSavedItem[slot];
		g_pSwimSavedItem[slot] = NULL;
		if( pRestore && !pPlayer->m_pActiveItem && pPlayer->m_pLastItem == pRestore )
		{
			pPlayer->SelectLastItem();
		}
	}
}

static void Player_UpdateSlide( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	float flNow = gpGlobals->time;
	BOOL bDuckNow = ( pPlayer->pev->button & IN_DUCK ) ? TRUE : FALSE;
	BOOL bDuckPressed = ( bDuckNow && !g_bPrevDuckBtn[slot] ) ? TRUE : FALSE;
	g_bPrevDuckBtn[slot] = bDuckNow;

	if( flNow < g_flSlideEnd[slot] - 5.0f )
	{
		g_bSlideActive[slot] = FALSE;
		g_flSlideEnd[slot] = 0.0f;
		g_flSlideCooldownEnd[slot] = 0.0f;
	}

	if( g_bSlideActive[slot] )
	{
		if( flNow >= g_flSlideEnd[slot] || pPlayer->pev->waterlevel >= 2 )
		{
			g_bSlideActive[slot] = FALSE;
			if( g_iTPAnimState[slot] == TP_ANIM_SLIDE )
				g_iTPAnimState[slot] = TP_ANIM_NONE;
			return;
		}

		float flFrac = ( flNow - g_flSlideStart[slot] ) / SLIDE_DURATION;
		if( flFrac < 0.0f ) flFrac = 0.0f;
		if( flFrac > 1.0f ) flFrac = 1.0f;

		float flSpeed = SLIDE_SPEED_START + ( SLIDE_SPEED_END - SLIDE_SPEED_START ) * flFrac;
		pPlayer->pev->velocity.x = g_vecSlideDir[slot].x * flSpeed;
		pPlayer->pev->velocity.y = g_vecSlideDir[slot].y * flSpeed;
		pPlayer->pev->flags |= FL_DUCKING;
		pPlayer->pev->view_ofs = Vector( 0.0f, 0.0f, 12.0f );
		return;
	}

	BOOL bOnGround = ( pPlayer->pev->flags & FL_ONGROUND ) ? TRUE : FALSE;
	float flHorizSpeed = pPlayer->pev->velocity.Length2D();

	if( bDuckPressed && bOnGround && pPlayer->pev->waterlevel < 2 &&
	    Player_IsSprinting( pPlayer ) && flHorizSpeed >= 180.0f &&
	    flNow >= g_flSlideCooldownEnd[slot] )
	{
		Vector vecDir( pPlayer->pev->velocity.x, pPlayer->pev->velocity.y, 0.0f );
		float flLen = vecDir.Length2D();
		if( flLen < 1.0f )
		{
			UTIL_MakeVectors( Vector( 0.0f, pPlayer->pev->v_angle.y, 0.0f ) );
			vecDir = gpGlobals->v_forward;
			vecDir.z = 0.0f;
			flLen = vecDir.Length2D();
		}
		if( flLen > 0.001f )
			vecDir = vecDir * ( 1.0f / flLen );

		g_vecSlideDir[slot] = vecDir;
		g_bSlideActive[slot] = TRUE;
		g_flSlideStart[slot] = flNow;
		g_flSlideEnd[slot] = flNow + SLIDE_DURATION;
		g_flSlideCooldownEnd[slot] = flNow + SLIDE_COOLDOWN;
		g_bPlayerSprinting[slot] = FALSE;

		pPlayer->pev->flags |= FL_DUCKING;
		pPlayer->pev->view_ofs = Vector( 0.0f, 0.0f, 12.0f );
		pPlayer->pev->velocity.x = vecDir.x * SLIDE_SPEED_START;
		pPlayer->pev->velocity.y = vecDir.y * SLIDE_SPEED_START;

		CLIENT_COMMAND( pPlayer->edict(), UTIL_VarArgs( "_player_slide %.2f\n", SLIDE_DURATION ) );
		int iTPSlide = pPlayer->LookupSequence( "slide" );
		if( iTPSlide >= 0 )
			Player_StartTPSeq( pPlayer, TP_ANIM_SLIDE, "slide", iTPSlide, SLIDE_DURATION, FALSE );
	}
}

void Player_ToggleUnarmed( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_bContraActive[slot] )
		return;

	ClearPendingSwitch( pPlayer );
	if( g_iSilencerState[slot] != 0 )
	{
		g_iSilencerState[slot] = 0;
		g_flSilencerStepTime[slot] = 0.0f;
		CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer_busy 0\n" );
	}

	if( pPlayer->m_pActiveItem )
	{
		CBasePlayerItem *pOld = pPlayer->m_pActiveItem;
		pPlayer->m_pLastItem = pOld;
		pOld->Holster();
		pPlayer->m_pActiveItem = NULL;
		pPlayer->pev->viewmodel = 0;
		pPlayer->pev->weaponmodel = 0;
		pPlayer->m_flNextAttack = UTIL_WeaponTimeBase();
		extern int gmsgCurWeapon;
		MESSAGE_BEGIN( MSG_ONE, gmsgCurWeapon, NULL, pPlayer->pev );
			WRITE_BYTE( 0 );
			WRITE_BYTE( 0 );
			WRITE_BYTE( 0 );
		MESSAGE_END();
	}
	else if( pPlayer->m_pLastItem )
	{
		pPlayer->SelectLastItem();
	}
}

void Player_ToggleSilencer( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_bContraActive[slot] || g_pPendingSwitchItem[slot] || g_iSilencerState[slot] != 0 )
		return;

	if( !pPlayer->m_pActiveItem || pPlayer->m_pActiveItem->m_iId != WEAPON_GLOCK )
		return;

	CBasePlayerWeapon *pGlock = (CBasePlayerWeapon *)pPlayer->m_pActiveItem;
	if( pGlock->m_fInReload )
		return;

	if( pGlock->pev->body == 0 )
	{
		// Poner silenciador: mostrar submodel 2 (body=1), reproducir add_silencer + pl_addsilencer.wav
		// y bloquear disparo/recarga hasta que termine la animacion completa
		float flDur = Player_GetModelSeqDuration( "models/v_9mmhandgun.mdl", 9, 61.0f / 18.0f );
		if( flDur < 1.0f )
			flDur = 61.0f / 18.0f;
		pGlock->pev->body = 1;
		CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer 1\n" );
		CLIENT_COMMAND( pPlayer->edict(), UTIL_VarArgs( "_glock_silencer_busy %.2f\n", flDur + 0.05f ) );
		Player_SendRawWeaponAnim( pPlayer, 9, 1 );
		EMIT_SOUND( ENT( pPlayer->pev ), CHAN_WEAPON, "weapons/pl_addsilencer.wav", 1.0f, ATTN_NORM );
		g_iSilencerState[slot] = 1;
		g_flSilencerStepTime[slot] = gpGlobals->time + flDur;
		pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + flDur + 0.05f;
		pGlock->m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + flDur + 0.05f;
		pGlock->m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + flDur + 0.05f;
		pGlock->m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + flDur + 0.15f;
	}
	else
	{
		// Quitar silenciador: primero holster (seq 8) con silenciador puesto, tras 1.0s draw (seq 7) sin silenciador
		CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer_busy 1.55\n" );
		Player_SendRawWeaponAnim( pPlayer, 8, 1 );
		g_iSilencerState[slot] = 2;
		g_flSilencerStepTime[slot] = gpGlobals->time + 1.0f;
		pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + 1.60f;
		pGlock->m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + 1.60f;
		pGlock->m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 1.60f;
		pGlock->m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 1.80f;
	}
}

static void Player_UpdateSilencer( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	if( g_iSilencerState[slot] == 0 )
		return;

	if( !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO ||
	    !pPlayer->m_pActiveItem || pPlayer->m_pActiveItem->m_iId != WEAPON_GLOCK ||
	    g_pPendingSwitchItem[slot] )
	{
		g_iSilencerState[slot] = 0;
		g_flSilencerStepTime[slot] = 0.0f;
		return;
	}

	if( gpGlobals->time < g_flSilencerStepTime[slot] )
		return;

	CBasePlayerWeapon *pGlock = (CBasePlayerWeapon *)pPlayer->m_pActiveItem;
	if( g_iSilencerState[slot] == 1 )
	{
		// Termina add_silencer
		g_iSilencerState[slot] = 0;
		g_flSilencerStepTime[slot] = 0.0f;
		pGlock->pev->body = 1;
		CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer 1\n" );
	}
	else if( g_iSilencerState[slot] == 2 )
	{
		// Ya paso 1.0s del holster -> draw sin silenciador (body=0)
		g_iSilencerState[slot] = 0;
		g_flSilencerStepTime[slot] = 0.0f;
		pGlock->pev->body = 0;
		CLIENT_COMMAND( pPlayer->edict(), "_glock_silencer 0\n" );
		Player_SendRawWeaponAnim( pPlayer, 7, 0 );
		pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + 0.55f;
		pGlock->m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + 0.55f;
		pGlock->m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 0.55f;
		pGlock->m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.80f;
	}
}

static void Player_ResetKickAndTP( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;
	int slot = PendingSwitchSlot( pPlayer );
	g_flKickCooldownEnd[slot] = 0.0f;
	g_flKickMsgCooldown[slot] = 0.0f;
	g_iTPAnimState[slot] = TP_ANIM_NONE;
	g_flTPAnimEnd[slot] = 0.0f;
	g_flTPJumpGraceUntil[slot] = 0.0f;
	g_bTPLeftGround[slot] = FALSE;
	CLIENT_COMMAND( pPlayer->edict(), "_legs_kick 0\n" );
	Player_StopDance( pPlayer );
	Player_ResetSilencer( pPlayer );
}

static void Player_StartTPSeq( CBasePlayer *pPlayer, int iState, const char *szSeq, int iFallbackSeq, float flDuration, BOOL bNoAutoEnd )
{
	int slot = PendingSwitchSlot( pPlayer );
	int iSeq = pPlayer->LookupSequence( szSeq );
	if( iSeq < 0 )
		iSeq = iFallbackSeq;

	g_iTPAnimState[slot] = iState;
	g_flTPAnimEnd[slot] = bNoAutoEnd ? 0.0f : ( gpGlobals->time + flDuration );

	pPlayer->pev->gaitsequence = 0;
	if( pPlayer->pev->sequence != iSeq || !bNoAutoEnd )
	{
		pPlayer->pev->sequence = iSeq;
		pPlayer->pev->frame = 0;
		pPlayer->ResetSequenceInfo();
	}
}

static void Player_OnJumpStart( CBasePlayer *pPlayer, BOOL bIsLongJump )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	g_flTPJumpGraceUntil[slot] = gpGlobals->time + 0.15f;
	g_bTPLeftGround[slot] = FALSE;

	if( bIsLongJump )
	{
		int iSeq = pPlayer->LookupSequence( "long_jump" );
		if( iSeq < 0 ) iSeq = 9;
		float flDur = Player_GetModelSeqDuration( "models/player.mdl", iSeq, 14.0f / 24.0f );
		Player_StartTPSeq( pPlayer, TP_ANIM_LJ_START, "long_jump", 9, flDur, FALSE );
	}
	else
	{
		int iSeq = pPlayer->LookupSequence( "jump" );
		if( iSeq < 0 ) iSeq = 8;
		float flDur = Player_GetModelSeqDuration( "models/player.mdl", iSeq, 0.50f );
		Player_StartTPSeq( pPlayer, TP_ANIM_JUMP_NORMAL, "jump", 8, flDur, FALSE );
	}
}

static void Player_UpdateThirdPersonAnims( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	float flNow = gpGlobals->time;
	int iState = g_iTPAnimState[slot];
	BOOL bOnGround = FBitSet( pPlayer->pev->flags, FL_ONGROUND ) ? TRUE : FALSE;

	// Si esta en agua profunda, devolver control a swim/treadwater
	if( pPlayer->pev->waterlevel > 1 )
	{
		if( iState != TP_ANIM_NONE && iState != TP_ANIM_KICK && iState != TP_ANIM_KICKDOWN )
			g_iTPAnimState[slot] = TP_ANIM_NONE;
		return;
	}

	// Si esta en el aire sin haber pulsado salto (cayendo de un borde) -> spinloop
	if( iState == TP_ANIM_NONE )
	{
		if( !bOnGround && pPlayer->pev->velocity.z < -120.0f )
		{
			g_bTPLeftGround[slot] = TRUE;
			Player_StartTPSeq( pPlayer, TP_ANIM_SPINLOOP, "spinloop", 12, 0.0f, TRUE );
		}
		return;
	}

	// Baile en 3ra persona (loop hasta cancelar)
	if( iState == TP_ANIM_DANCE )
		return;

	// Slide en 3ra persona
	if( iState == TP_ANIM_SLIDE )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
			g_iTPAnimState[slot] = TP_ANIM_NONE;
		return;
	}

	// Patada en 3ra persona
	if( iState == TP_ANIM_KICK || iState == TP_ANIM_KICKDOWN )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
		{
			if( !bOnGround )
			{
				g_bTPLeftGround[slot] = TRUE;
				Player_StartTPSeq( pPlayer, TP_ANIM_SPINLOOP, "spinloop", 12, 0.0f, TRUE );
			}
			else
			{
				g_iTPAnimState[slot] = TP_ANIM_NONE;
			}
		}
		return;
	}

	// Aterrizaje final
	if( iState == TP_ANIM_LAND_FIN )
	{
		float flSpeed2D = pPlayer->pev->velocity.Length2D();
		BOOL bCrouching = ( FBitSet( pPlayer->pev->flags, FL_DUCKING ) || ( pPlayer->pev->button & IN_DUCK ) ) ? TRUE : FALSE;
		if( flNow >= g_flTPAnimEnd[slot] || flSpeed2D > 20.0f || bCrouching )
			g_iTPAnimState[slot] = TP_ANIM_NONE;
		return;
	}

	// Estados de salto / long jump / caida
	if( !bOnGround )
		g_bTPLeftGround[slot] = TRUE;

	// Si toca el piso en cualquier momento -> cancela todo y pone aterrizarfin
	if( bOnGround && ( g_bTPLeftGround[slot] || flNow >= g_flTPJumpGraceUntil[slot] ) )
	{
		int iSeqFin = pPlayer->LookupSequence( "aterrizarfin" );
		if( iSeqFin < 0 ) iSeqFin = 15;
		float flDurFin = Player_GetModelSeqDuration( "models/player.mdl", iSeqFin, 31.0f / 24.0f );
		Player_StartTPSeq( pPlayer, TP_ANIM_LAND_FIN, "aterrizarfin", 15, flDurFin, FALSE );
		g_bTPLeftGround[slot] = FALSE;
		return;
	}

	if( iState == TP_ANIM_JUMP_NORMAL )
	{
		if( pPlayer->pev->velocity.z < 0.0f || flNow >= g_flTPAnimEnd[slot] )
			Player_StartTPSeq( pPlayer, TP_ANIM_SPINLOOP, "spinloop", 12, 0.0f, TRUE );
	}
	else if( iState == TP_ANIM_LJ_START )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
			Player_StartTPSeq( pPlayer, TP_ANIM_LJ_LOOP1, "long_jumploop", 10, 2.0f, FALSE );
	}
	else if( iState == TP_ANIM_LJ_LOOP1 )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
		{
			int iSeq = pPlayer->LookupSequence( "long_jumpaterrizar" );
			if( iSeq < 0 ) iSeq = 13;
			float flDur = Player_GetModelSeqDuration( "models/player.mdl", iSeq, 11.0f / 24.0f );
			Player_StartTPSeq( pPlayer, TP_ANIM_LJ_LAND1, "long_jumpaterrizar", 13, flDur, FALSE );
		}
	}
	else if( iState == TP_ANIM_LJ_LAND1 )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
			Player_StartTPSeq( pPlayer, TP_ANIM_LJ_LOOP2, "long_jumploop2", 11, 3.0f, FALSE );
	}
	else if( iState == TP_ANIM_LJ_LOOP2 )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
		{
			int iSeq = pPlayer->LookupSequence( "aterrizarspin" );
			if( iSeq < 0 ) iSeq = 14;
			float flDur = Player_GetModelSeqDuration( "models/player.mdl", iSeq, 21.0f / 24.0f );
			Player_StartTPSeq( pPlayer, TP_ANIM_LJ_ATERSPIN, "aterrizarspin", 14, flDur, FALSE );
		}
	}
	else if( iState == TP_ANIM_LJ_ATERSPIN )
	{
		if( flNow >= g_flTPAnimEnd[slot] )
			Player_StartTPSeq( pPlayer, TP_ANIM_SPINLOOP, "spinloop", 12, 0.0f, TRUE );
	}
}

static BOOL Kick_AlreadyHit( CBaseEntity *pEnt, CBaseEntity **pList, int *piCount )
{
	for( int i = 0; i < *piCount; i++ )
	{
		if( pList[i] == pEnt )
			return TRUE;
	}
	if( *piCount < 16 )
	{
		pList[*piCount] = pEnt;
		( *piCount )++;
	}
	return FALSE;
}

static BOOL Kick_ApplyHit( CBasePlayer *pPlayer, CBaseEntity *pEnt, const Vector &vecFwdFlat, BOOL bKickDown, BOOL bHasBattery, float flDamage )
{
	if( !pEnt || pEnt == pPlayer || FNullEnt( pEnt->edict() ) )
		return FALSE;

	BOOL bIsDeadCorpse = ( pEnt->pev->deadflag == DEAD_DEAD || ( ( pEnt->pev->flags & FL_MONSTER ) && pEnt->pev->health <= 0.0f ) );

	// Puertas: abrirlas de una patada
	if( FClassnameIs( pEnt->pev, "func_door" ) || FClassnameIs( pEnt->pev, "func_door_rotating" ) )
	{
		pEnt->Use( pPlayer, pPlayer, USE_ON, 0 );
		return TRUE;
	}

	// Rompibles (muebles, cajas, alcantarillas/rejillas)
	if( FClassnameIs( pEnt->pev, "func_breakable" ) )
	{
		pEnt->TakeDamage( pPlayer->pev, pPlayer->pev, flDamage, DMG_CLUB );
		return TRUE;
	}

	// Empujables (cajas/muebles movibles)
	if( FClassnameIs( pEnt->pev, "func_pushable" ) )
	{
		pEnt->TakeDamage( pPlayer->pev, pPlayer->pev, flDamage * 0.5f, DMG_CLUB );
		pEnt->pev->velocity = pEnt->pev->velocity + vecFwdFlat * ( bHasBattery ? 240.0f : 160.0f );
		return TRUE;
	}

	// No danar NPCs aliados vivos (Barney, cientificos, etc.)
	if( !bIsDeadCorpse && pEnt->MyMonsterPointer() && pPlayer->IRelationship( pEnt ) == R_AL )
		return FALSE;

	// Pisotear cuerpos y bichos chicos (headcrab) con kickdown -> reventar
	if( bKickDown && ( bIsDeadCorpse || FClassnameIs( pEnt->pev, "monster_headcrab" ) || FClassnameIs( pEnt->pev, "monster_babycrab" ) ) )
	{
		CBaseMonster *pMon = pEnt->MyMonsterPointer();
		if( pMon && bIsDeadCorpse )
		{
			pMon->GibMonster();
			return TRUE;
		}
		if( pEnt->pev->takedamage != DAMAGE_NO )
		{
			pEnt->TakeDamage( pPlayer->pev, pPlayer->pev, flDamage, DMG_CLUB | DMG_ALWAYSGIB );
			return TRUE;
		}
		return FALSE;
	}

	if( pEnt->pev->solid == SOLID_NOT || pEnt->pev->takedamage == DAMAGE_NO )
		return FALSE;

	// NPCs / monstruos / enemigos
	pEnt->TakeDamage( pPlayer->pev, pPlayer->pev, flDamage, bKickDown ? ( DMG_CLUB | DMG_ALWAYSGIB ) : DMG_CLUB );

	// Empuje minimo al NPC
	if( pEnt->pev->movetype == MOVETYPE_STEP || pEnt->pev->movetype == MOVETYPE_WALK )
	{
		pEnt->pev->velocity = pEnt->pev->velocity + vecFwdFlat * ( bHasBattery ? 160.0f : 110.0f ) + Vector( 0, 0, 35.0f );
	}
	return TRUE;
}

void Player_DoKick( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->deadflag != DEAD_NO )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	float flNow = gpGlobals->time;

	if( flNow < g_flKickCooldownEnd[slot] - 10.0f )
		g_flKickCooldownEnd[slot] = 0.0f;

	if( flNow < g_flKickCooldownEnd[slot] )
		return;

	// No patear agachado (si esta haciendo slide SI se permite patear)
	if( !Player_IsSliding( pPlayer ) && ( FBitSet( pPlayer->pev->flags, FL_DUCKING ) || ( pPlayer->pev->button & IN_DUCK ) ) )
	{
		if( flNow >= g_flKickMsgCooldown[slot] )
		{
			Player_ShowContraHud( pPlayer, "No puedes patear si estas agachado", 1.2f, 255, 160, 40 );
			g_flKickMsgCooldown[slot] = flNow + 0.6f;
		}
		return;
	}

	// Pitch en GoldSrc: negativo = arriba, positivo = abajo (permitido patear arriba y abajo)
	float flPitch = pPlayer->pev->v_angle.x;
	BOOL bKickDown = ( flPitch > KICK_DOWN_PITCH ) ? TRUE : FALSE;

	// Bateria del traje HEV: con bateria gasta -10 y hace 280 dano; sin bateria hace 150
	BOOL bHasBattery = ( pPlayer->pev->armorvalue > 0.0f ) ? TRUE : FALSE;
	if( bHasBattery )
	{
		pPlayer->pev->armorvalue -= KICK_BATTERY_COST;
		if( pPlayer->pev->armorvalue < 0.0f )
			pPlayer->pev->armorvalue = 0.0f;
	}
	float flDamage = bHasBattery ? KICK_DMG_BATTERY : KICK_DMG_NORMAL;

	if( g_bDanceActive[slot] )
		Player_StopDance( pPlayer );

	// Animacion 3ra persona (player.mdl): si esta en slide, mantener la animacion de slide (no reproducir kick en 3P)
	if( !Player_IsSliding( pPlayer ) )
	{
		int iTPSeq = pPlayer->LookupSequence( bKickDown ? "kickdown" : "kick" );
		if( iTPSeq < 0 )
			iTPSeq = bKickDown ? 84 : 83;
		float flTPDur = Player_GetModelSeqDuration( "models/player.mdl", iTPSeq, 19.0f / 18.0f );
		Player_StartTPSeq( pPlayer, bKickDown ? TP_ANIM_KICKDOWN : TP_ANIM_KICK, bKickDown ? "kickdown" : "kick", bKickDown ? 84 : 83, flTPDur, FALSE );
	}
	pPlayer->pev->punchangle.x += bKickDown ? 2.5f : -2.0f;

	// Direcciones (guardar primero vecFwdAim antes de recalcular vecFwdFlat)
	UTIL_MakeVectors( pPlayer->pev->v_angle );
	Vector vecFwdAim = gpGlobals->v_forward;
	UTIL_MakeVectors( Vector( 0.0f, pPlayer->pev->v_angle.y, 0.0f ) );
	Vector vecFwdFlat = gpGlobals->v_forward;

	Vector vecPlayerOrg = pPlayer->pev->origin;
	Vector vecEye = pPlayer->GetGunPosition();

	BOOL bCountered = FALSE;
	BOOL bHitSomething = FALSE;

	// 1. COUNTER DE GRANADAS / GLAUNCHER (SOLO patada normal, NO kickdown)
	if( !bKickDown )
	{
		CBaseEntity *pGren = NULL;
		while( ( pGren = UTIL_FindEntityInSphere( pGren, vecPlayerOrg + Vector( 0, 0, 16.0f ), 130.0f ) ) != NULL )
		{
			if( !FClassnameIs( pGren->pev, "grenade" ) )
				continue;
			if( FBitSet( pGren->pev->spawnflags, 0x0001 ) ) // omitir satchel
				continue;
			if( pGren->pev->solid == SOLID_NOT || ( pGren->pev->effects & EF_NODRAW ) )
				continue;

			Vector vecToG = pGren->pev->origin - vecPlayerOrg;
			Vector vecToGFlat = Vector( vecToG.x, vecToG.y, 0.0f );
			float flDist2D = vecToGFlat.Length();
			float flDotFront = ( flDist2D > 0.001f ) ? DotProduct( vecToGFlat / flDist2D, vecFwdFlat ) : 1.0f;

			// Solo si esta adelante (nunca atras)
			if( flDotFront < 0.05f && !( flDist2D < 52.0f && flDotFront >= -0.25f ) )
				continue;

			float flSpeed = pGren->pev->velocity.Length();
			Vector vecToPlayer = vecPlayerOrg + Vector( 0, 0, 16.0f ) - pGren->pev->origin;
			float flToward = ( flSpeed > 80.0f && vecToPlayer.Length() > 0.001f )
				? DotProduct( pGren->pev->velocity.Normalize(), vecToPlayer.Normalize() )
				: -1.0f;

			edict_t *pentOrigOwner = pGren->pev->owner;
			if( flSpeed > 80.0f && flToward > 0.15f )
			{
				// Proyectil entrante (granada lanzada o glauncher HECU) -> devolver al atacante
				Vector vecDir = vecFwdAim;
				if( pentOrigOwner && !FNullEnt( pentOrigOwner ) && pentOrigOwner != pPlayer->edict() )
				{
					Vector vecTarget = pentOrigOwner->v.origin + pentOrigOwner->v.view_ofs;
					Vector vecBack = vecTarget - pGren->pev->origin;
					if( vecBack.Length() > 1.0f )
						vecDir = vecBack.Normalize();
				}
				float flNewSpeed = ( flSpeed * 1.15f > 680.0f ) ? ( flSpeed * 1.15f ) : 680.0f;
				pGren->pev->velocity = vecDir * flNewSpeed;
				if( pGren->pev->dmgtime > 0.0f && pGren->pev->dmgtime < flNow + 1.2f )
					pGren->pev->dmgtime = flNow + 1.5f;
			}
			else
			{
				// Granada en el piso o rodando cerca -> patear tipo futbol hacia donde miras
				Vector vecKickDir = vecFwdAim;
				if( vecKickDir.z < 0.22f )
					vecKickDir.z = 0.22f;
				vecKickDir = vecKickDir.Normalize();
				pGren->pev->velocity = vecKickDir * ( bHasBattery ? 720.0f : 580.0f );
				pGren->pev->origin.z += 4.0f;
			}

			pGren->pev->owner = pPlayer->edict();
			pGren->pev->angles = UTIL_VecToAngles( pGren->pev->velocity );
			bCountered = TRUE;
		}
	}

	// 1b. PATEAR SATCHEL CHARGES Y GIBS (funciona en patada normal y kickdown)
	{
		Vector vecObjSearch = bKickDown
			? ( vecPlayerOrg + vecFwdFlat * 22.0f + Vector( 0, 0, -10.0f ) )
			: ( vecPlayerOrg + vecFwdFlat * 28.0f + Vector( 0, 0, 12.0f ) );
		float flObjRadius = bKickDown ? 115.0f : 125.0f;

		CBaseEntity *pObj = NULL;
		while( ( pObj = UTIL_FindEntityInSphere( pObj, vecObjSearch, flObjRadius ) ) != NULL )
		{
			BOOL bIsSatchel = FClassnameIs( pObj->pev, "monster_satchel" );
			BOOL bIsGib = FClassnameIs( pObj->pev, "gib" );
			if( !bIsSatchel && !bIsGib )
				continue;
			if( pObj->pev->effects & EF_NODRAW )
				continue;
			if( bIsGib && pObj->pev->rendermode == kRenderTransTexture && pObj->pev->renderamt < 40 )
				continue;

			Vector vecToO = pObj->pev->origin - vecPlayerOrg;
			Vector vecToOFlat = Vector( vecToO.x, vecToO.y, 0.0f );
			float flODist2D = vecToOFlat.Length();
			float flODot = ( flODist2D > 0.001f ) ? DotProduct( vecToOFlat / flODist2D, vecFwdFlat ) : 1.0f;

			if( !bKickDown )
			{
				if( flODot < 0.05f && !( flODist2D < 56.0f && flODot >= -0.25f ) )
					continue;
			}
			else
			{
				if( flODist2D > 95.0f || ( flODist2D > 42.0f && flODot < -0.10f ) )
					continue;
			}

			if( bIsSatchel )
			{
				// Preservar pev->owner para que tu detonador siga funcionando
				Vector vecKickDir = vecFwdAim;
				if( vecKickDir.z < 0.25f )
					vecKickDir.z = 0.25f;
				vecKickDir = vecKickDir.Normalize();
				pObj->pev->movetype = MOVETYPE_BOUNCE;
				pObj->pev->flags &= ~FL_ONGROUND;
				pObj->pev->velocity = vecKickDir * ( bHasBattery ? 680.0f : 520.0f );
				pObj->pev->avelocity = Vector( RANDOM_FLOAT( -180.0f, 180.0f ), RANDOM_FLOAT( -240.0f, 240.0f ), RANDOM_FLOAT( -180.0f, 180.0f ) );
				pObj->pev->origin.z += 4.0f;
				bHitSomething = TRUE;
			}
			else
			{
				// Gibs (cabezas, piernas, organos, partes alien) -> pateables con dispersion y giro
				Vector vecKickDir = vecFwdAim;
				vecKickDir.x += RANDOM_FLOAT( -0.10f, 0.10f );
				vecKickDir.y += RANDOM_FLOAT( -0.10f, 0.10f );
				if( vecKickDir.z < 0.28f )
					vecKickDir.z = 0.28f;
				vecKickDir = vecKickDir.Normalize();
				pObj->pev->movetype = MOVETYPE_BOUNCE;
				pObj->pev->flags &= ~FL_ONGROUND;
				pObj->pev->velocity = vecKickDir * ( bHasBattery ? RANDOM_FLOAT( 560.0f, 760.0f ) : RANDOM_FLOAT( 380.0f, 540.0f ) );
				pObj->pev->avelocity = Vector( RANDOM_FLOAT( -480.0f, 480.0f ), RANDOM_FLOAT( -480.0f, 480.0f ), RANDOM_FLOAT( -480.0f, 480.0f ) );
				pObj->pev->origin.z += 2.0f;
				bHitSomething = TRUE;
			}
		}
	}

	// 2. Golpe en cono frontal cerrado (sin pegar de lejos ni muy de costado)
	CBaseEntity *pHitList[16];
	int iHitCount = 0;

	Vector vecSearchCenter = bKickDown
		? ( vecPlayerOrg + vecFwdFlat * 16.0f + Vector( 0, 0, -14.0f ) )
		: ( vecPlayerOrg + vecFwdFlat * 32.0f + Vector( 0, 0, 20.0f ) );
	float flRadius    = bKickDown ? 60.0f : 56.0f;
	float flMinDot    = bKickDown ? 0.10f : 0.62f;
	float flMaxDist2D = bKickDown ? 62.0f : 72.0f;
	float flMaxZDiff  = bKickDown ? 64.0f : 58.0f;

	CBaseEntity *pEnt = NULL;
	while( ( pEnt = UTIL_FindEntityInSphere( pEnt, vecSearchCenter, flRadius ) ) != NULL )
	{
		if( pEnt == pPlayer )
			continue;

		Vector vecEntPos = pEnt->Center();
		if( fabs( vecEntPos.z - vecPlayerOrg.z ) > flMaxZDiff )
			continue;

		Vector vecToEnt = Vector( vecEntPos.x - vecPlayerOrg.x, vecEntPos.y - vecPlayerOrg.y, 0.0f );
		float flDist2D = vecToEnt.Length();
		if( flDist2D > flMaxDist2D )
			continue;

		float flDot = ( flDist2D > 0.001f ) ? DotProduct( vecToEnt / flDist2D, vecFwdFlat ) : 1.0f;
		if( flDot < flMinDot )
			continue;

		// No patear enemigos detras de una pared
		TraceResult trLOS;
		UTIL_TraceLine( vecEye, vecEntPos, ignore_monsters, pPlayer->edict(), &trLOS );
		if( trLOS.flFraction < 0.99f && trLOS.pHit != pEnt->edict() )
			continue;

		if( Kick_AlreadyHit( pEnt, pHitList, &iHitCount ) )
			continue;

		if( Kick_ApplyHit( pPlayer, pEnt, vecFwdFlat, bKickDown, bHasBattery, flDamage ) )
			bHitSomething = TRUE;
	}

	// 3. Trazo corto adelante para puertas/rejillas/alcantarillas grandes cuyo centro este lejos
	TraceResult tr;
	Vector vecTraceEnd = vecEye + ( bKickDown ? vecFwdAim : vecFwdFlat ) * ( bKickDown ? 66.0f : 62.0f );
	UTIL_TraceLine( vecEye, vecTraceEnd, dont_ignore_monsters, pPlayer->edict(), &tr );
	if( tr.flFraction < 1.0f && !FNullEnt( tr.pHit ) )
	{
		CBaseEntity *pHitEnt = CBaseEntity::Instance( tr.pHit );
		if( pHitEnt && !Kick_AlreadyHit( pHitEnt, pHitList, &iHitCount ) )
		{
			if( Kick_ApplyHit( pPlayer, pHitEnt, vecFwdFlat, bKickDown, bHasBattery, flDamage ) )
				bHitSomething = TRUE;
		}
	}

	// 4. Sacudida de camara + impacto visual + sonidos (CHAN_AUTO para no cortar respiracion ni corazon)
	if( bCountered )
	{
		UTIL_ScreenShake( vecPlayerOrg, 12.5f, 165.0f, 0.38f, 160.0f );
		pPlayer->pev->punchangle.x -= 6.5f;
		pPlayer->pev->punchangle.z += RANDOM_FLOAT( -3.5f, 3.5f );
		UTIL_ScreenFade( pPlayer, Vector( 255, 255, 255 ), 0.14f, 0.0f, 75, FFADE_IN );
		EMIT_SOUND( ENT( pPlayer->pev ), CHAN_AUTO, "player/gordon/kickcounter.wav", 1.0f, ATTN_NORM );
	}
	else if( bHitSomething )
	{
		UTIL_ScreenShake( vecPlayerOrg, bHasBattery ? 10.0f : 6.5f, 130.0f, 0.30f, 128.0f );
		pPlayer->pev->punchangle.x += bKickDown ? 5.5f : -4.8f;
		pPlayer->pev->punchangle.z += RANDOM_FLOAT( -2.8f, 2.8f );
		EMIT_SOUND( ENT( pPlayer->pev ), CHAN_AUTO, bHasBattery ? "player/gordon/kickhitbatery.wav" : "player/gordon/kickhit.wav", 1.0f, ATTN_NORM );
	}
	else
	{
		EMIT_SOUND( ENT( pPlayer->pev ), CHAN_AUTO, bHasBattery ? "player/gordon/kickmissbatery.wav" : "player/gordon/kickmiss.wav", 1.0f, ATTN_NORM );
	}

	BOOL bDidHit = ( bCountered || bHitSomething ) ? TRUE : FALSE;
	g_flKickCooldownEnd[slot] = flNow + ( bDidHit ? KICK_COOLDOWN_HIT : KICK_COOLDOWN_MISS );
	// Bloquear disparo menos de 1s mientras baja el arma al patear (sin cortar si esta poniendo silenciador)
	if( g_iSilencerState[slot] == 0 )
	{
		float flKickFireLock = bDidHit ? 0.70f : 0.50f;
		if( pPlayer->m_flNextAttack < UTIL_WeaponTimeBase() + flKickFireLock )
			pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + flKickFireLock;
	}
	CLIENT_COMMAND( pPlayer->edict(), bDidHit ? "_legs_kick 2\n" : "_legs_kick 1\n" );
}

static void ResetSprintAndRegen( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	g_bPlayerSprinting[slot] = FALSE;
	g_bPlayerAiming[slot] = FALSE;
	g_bPlayerRegening[slot] = FALSE;
	g_flSprintArmorCarry[slot] = 0.0f;
	g_flSprintLastTick[slot] = gpGlobals->time;
	g_flPlayerLastDamage[slot] = 0.0f;
	g_flPlayerNextRegen[slot] = 0.0f;
	g_flPlayerNextBreathe[slot] = 0.0f;
	g_bPlayerWasLowHP[slot] = FALSE;
	g_flPlayerNextHeartbeat[slot] = 0.0f;
	g_bPlayerHeartbeat[slot] = FALSE;
	STOP_SOUND( ENT( pPlayer->pev ), CHAN_STATIC, "player/breathe1.wav" );
	STOP_SOUND( ENT( pPlayer->pev ), CHAN_STATIC, "player/CorazonLatiendo.wav" );
	pPlayer->pev->maxspeed = 0.0f;
	g_flRespawnUnfreezeTime[slot] = 0.0f;
	g_bImmortalPending[slot] = FALSE;
	g_flImmortalEndTime[slot] = 0.0f;
	g_iImmortalLastSec[slot] = 0;
	g_flShieldEndTime[slot] = 0.0f;
	g_iShieldLastSec[slot] = 0;
	g_bShieldBtnShown[slot] = FALSE;
	g_bDiedDrowned[slot] = FALSE;
	StopDrownSequence( pPlayer, TRUE );
	pPlayer->EnableControl( TRUE );
	ResetCounterAttack( pPlayer );
	Player_ResetKickAndTP( pPlayer );
}

static void UpdateSprintAndRegen( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() )
		return;

	int slot = PendingSwitchSlot( pPlayer );
	float flNow = gpGlobals->time;
	float flDt = flNow - g_flSprintLastTick[slot];
	g_flSprintLastTick[slot] = flNow;
	if( flDt < 0.0f || flDt > 0.25f )
		flDt = 0.0f;

	if( g_flRespawnUnfreezeTime[slot] > 0.0f && flNow >= g_flRespawnUnfreezeTime[slot] )
	{
		g_flRespawnUnfreezeTime[slot] = 0.0f;
		pPlayer->EnableControl( TRUE );
		pPlayer->m_flNextAttack = UTIL_WeaponTimeBase();
		if( g_bImmortalPending[slot] )
			StartImmortalCountdown( pPlayer );
	}

	// Contador Inmortalidad (canal 4, arriba y = 0.08)
	if( g_flImmortalEndTime[slot] > 0.0f )
	{
		float flRemain = g_flImmortalEndTime[slot] - flNow;
		if( flRemain <= 0.0f )
		{
			g_flImmortalEndTime[slot] = 0.0f;
			g_iImmortalLastSec[slot] = 0;
			Player_ShowTopHud( pPlayer, 4, 0.08f, "Ve soldado", 2.0f, 120, 255, 120 );
		}
		else
		{
			int iSec = (int)ceil( flRemain );
			if( iSec > 10 ) iSec = 10;
			char szBuf[64];
			snprintf( szBuf, sizeof( szBuf ), "Inmortalidad: %d", iSec );

			if( iSec <= 3 )
			{
				if( flNow >= g_flImmortalFlashNext[slot] )
				{
					g_bImmortalFlash[slot] = !g_bImmortalFlash[slot];
					g_flImmortalFlashNext[slot] = flNow + 0.20f;
					if( g_bImmortalFlash[slot] )
						Player_ShowTopHud( pPlayer, 4, 0.08f, szBuf, 0.30f, 255, 40, 40 );
					else
						Player_ShowTopHud( pPlayer, 4, 0.08f, szBuf, 0.30f, 255, 255, 255 );
				}
			}
			else if( iSec != g_iImmortalLastSec[slot] )
			{
				g_iImmortalLastSec[slot] = iSec;
				Player_ShowTopHud( pPlayer, 4, 0.08f, szBuf, 1.2f, 255, 255, 255 );
			}
		}
	}

	// Boton de Escudo cada 60s y contador Escudo: 5..0 (canal 2, y = 0.14)
	if( g_flShieldCooldownEnd[slot] > flNow + SHIELD_COOLDOWN )
		g_flShieldCooldownEnd[slot] = flNow + SHIELD_COOLDOWN;

	if( !g_bShieldBtnShown[slot] && flNow >= g_flShieldCooldownEnd[slot] )
	{
		CLIENT_COMMAND( pPlayer->edict(), "_shield_btn_show\n" );
		CLIENT_COMMAND( pPlayer->edict(), "touch_show shield\n" );
		g_bShieldBtnShown[slot] = TRUE;
	}

	if( g_flShieldEndTime[slot] > 0.0f )
	{
		float flRemain = g_flShieldEndTime[slot] - flNow;
		if( flRemain <= 0.0f )
		{
			g_flShieldEndTime[slot] = 0.0f;
			g_iShieldLastSec[slot] = 0;
		}
		else
		{
			int iSec = (int)ceil( flRemain );
			if( iSec > 5 ) iSec = 5;
			if( iSec != g_iShieldLastSec[slot] )
			{
				g_iShieldLastSec[slot] = iSec;
				char szBuf[64];
				snprintf( szBuf, sizeof( szBuf ), "Escudo: %d", iSec );
				Player_ShowTopHud( pPlayer, 2, 0.14f, szBuf, 1.2f, 80, 210, 255 );
			}
		}
	}

	UpdateCounterAttack( pPlayer );

	// 1. Control de velocidad al bailar, apuntar (iron sight) y gasto de bateria HEV al usar +supercorrer
	if( g_bDanceActive[slot] )
	{
		g_bPlayerSprinting[slot] = FALSE;
		pPlayer->pev->maxspeed = DANCE_MOVE_SPEED;
	}
	else if( g_bPlayerAiming[slot] )
	{
		g_bPlayerSprinting[slot] = FALSE;
		pPlayer->pev->maxspeed = AIM_WALK_SPEED;
	}
	else if( g_bPlayerSprinting[slot] )
	{
		BOOL bHasSuit = ( pPlayer->pev->weapons & ( 1 << WEAPON_SUIT ) ) ? TRUE : FALSE;

		if( bHasSuit && pPlayer->pev->armorvalue > 0.0f )
		{
			pPlayer->pev->maxspeed = SPRINT_SPEED_SUIT;

			if( pPlayer->pev->velocity.Length2D() > 260.0f && flDt > 0.0f )
			{
				g_flSprintArmorCarry[slot] += SPRINT_ARMOR_DRAIN_RATE * flDt;
				int iDrain = (int)g_flSprintArmorCarry[slot];
				if( iDrain > 0 )
				{
					g_flSprintArmorCarry[slot] -= (float)iDrain;
					pPlayer->pev->armorvalue -= (float)iDrain;
					if( pPlayer->pev->armorvalue <= 0.0f )
					{
						pPlayer->pev->armorvalue = 0.0f;
						g_flSprintArmorCarry[slot] = 0.0f;
						EMIT_SOUND( ENT( pPlayer->pev ), CHAN_AUTO, "player/gordon/armor_empty.wav", 1.0f, ATTN_NONE );
					}
				}
			}
		}
		else
		{
			// Sin bateria o sin traje: limitado a 300
			pPlayer->pev->maxspeed = SPRINT_SPEED_NOSUIT;
		}
	}
	else
	{
		pPlayer->pev->maxspeed = 0.0f;
	}

	// 2. Regeneracion lenta cuando baja de 30% de vida hasta recuperar max_health
	float flMaxHP = ( pPlayer->pev->max_health > 0.0f ) ? pPlayer->pev->max_health : 100.0f;
	if( pPlayer->pev->health > 0.0f && pPlayer->pev->health < flMaxHP * REGEN_HEALTH_THRESHOLD )
		g_bPlayerRegening[slot] = TRUE;

	if( g_bPlayerRegening[slot] )
	{
		if( pPlayer->pev->health >= flMaxHP )
		{
			g_bPlayerRegening[slot] = FALSE;
		}
		else if( flNow - g_flPlayerLastDamage[slot] >= REGEN_DAMAGE_DELAY )
		{
			if( flNow >= g_flPlayerNextRegen[slot] )
			{
				pPlayer->pev->health += 1.0f;
				if( pPlayer->pev->health >= flMaxHP )
				{
					pPlayer->pev->health = flMaxHP;
					g_bPlayerRegening[slot] = FALSE;
				}
				g_flPlayerNextRegen[slot] = flNow + REGEN_TICK_INTERVAL;
			}
		}
	}
	// 3. Respiracion con poca vida (< 35 HP), audio de 7 segundos sin loop infinito
	if( pPlayer->pev->health > 0.0f && pPlayer->pev->health < 35.0f )
	{
		if( flNow >= g_flPlayerNextBreathe[slot] )
		{
			STOP_SOUND( ENT( pPlayer->pev ), CHAN_STATIC, "player/breathe1.wav" );
			EMIT_SOUND_DYN( ENT( pPlayer->pev ), CHAN_STATIC, "player/breathe1.wav", 0.65f, ATTN_NORM, 0, PITCH_NORM );
			g_flPlayerNextBreathe[slot] = flNow + 7.0f;
			g_bPlayerWasLowHP[slot] = TRUE;
		}
	}
	else if( g_bPlayerWasLowHP[slot] )
	{
		// Al llegar a 35+ HP no lo vuelve a disparar; espera a que acaben los 7s y lo detiene por seguridad
		if( flNow >= g_flPlayerNextBreathe[slot] )
		{
			STOP_SOUND( ENT( pPlayer->pev ), CHAN_STATIC, "player/breathe1.wav" );
			g_bPlayerWasLowHP[slot] = FALSE;
			g_flPlayerNextBreathe[slot] = 0.0f;
		}
	}

	// 4. Corazon latiendo: inicia en <= 10 HP, sigue hasta llegar a 25 HP (audio de 1s)
	if( pPlayer->pev->health > 0.0f && pPlayer->pev->health <= 10.0f )
	{
		g_bPlayerHeartbeat[slot] = TRUE;
	}
	else if( pPlayer->pev->health >= 25.0f )
	{
		if( g_bPlayerHeartbeat[slot] )
		{
			STOP_SOUND( ENT( pPlayer->pev ), CHAN_STATIC, "player/CorazonLatiendo.wav" );
			g_bPlayerHeartbeat[slot] = FALSE;
			g_flPlayerNextHeartbeat[slot] = 0.0f;
		}
	}

	if( g_bPlayerHeartbeat[slot] && pPlayer->pev->health > 0.0f && flNow >= g_flPlayerNextHeartbeat[slot] )
	{
		EMIT_SOUND_DYN( ENT( pPlayer->pev ), CHAN_STATIC, "player/CorazonLatiendo.wav", 0.85f, ATTN_NONE, 0, PITCH_NORM );
		g_flPlayerNextHeartbeat[slot] = flNow + 1.0f;
	}
}
// El arma sigue en el inventario? (evita usar un puntero a un arma ya borrada)
static BOOL PlayerOwnsItem( CBasePlayer *pPlayer, CBasePlayerItem *pItem )
{
	for( int i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		for( CBasePlayerItem *p = pPlayer->m_rgpPlayerItems[i]; p; p = p->m_pNext )
		{
			if( p == pItem )
				return TRUE;
		}
	}
	return FALSE;
}
static float Player_GetModelSeqDuration( const char *szModel, int iSeq, float flFallback )
{
	if( !szModel || !szModel[0] || iSeq < 0 )
		return flFallback;

	float flDur = flFallback;
	int iLen = 0;
	byte *pFile = LOAD_FILE_FOR_ME( (char *)szModel, &iLen );
	if( pFile )
	{
		if( iLen >= (int)sizeof( studiohdr_t ) )
		{
			studiohdr_t *phdr = (studiohdr_t *)pFile;
			if( memcmp( pFile, "IDST", 4 ) == 0 && iSeq < phdr->numseq && phdr->seqindex > 0 &&
			    phdr->seqindex + phdr->numseq * (int)sizeof( mstudioseqdesc_t ) <= iLen )
			{
				mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( pFile + phdr->seqindex );
				if( pseq[iSeq].fps > 0.0f && pseq[iSeq].numframes > 1 )
				{
					float flFrame = 1.0f / pseq[iSeq].fps;
					float flMargin = ( flFrame * 1.5f > 0.05f ) ? ( flFrame * 1.5f ) : 0.05f;
					flDur = (float)( pseq[iSeq].numframes - 1 ) / pseq[iSeq].fps - flMargin;
					if( flDur < 0.05f )
						flDur = 0.05f;
				}
			}
		}
		FREE_FILE( pFile );
	}
	return flDur;
}

// Si quieres fijar el holster en SEGUNDOS exactos por arma, cambia 0.0f por tu tiempo (ej: 0.45f).
// Con 0.0f usa la duracion exacta automatica del .mdl (sin el frame extra).
static float Player_GetHolsterSeconds( const char *szModel, int iHolsterAnim )
{
	struct HolsterOverride { const char *szSubstr; float flSeconds; };
	static const HolsterOverride kOverrides[] = {
		{ "v_crowbar",      0.0f },
		{ "v_9mmhandgun",   0.0f },
		{ "v_357",          0.0f },
		{ "v_9mmar",        0.0f },
		{ "v_shotgun",      0.0f },
		{ "v_crossbow",     0.0f },
		{ "v_rpg",          0.0f },
		{ "v_gauss",        0.0f },
		{ "v_egon",         0.0f },
		{ "v_hgun",         0.0f },
		{ "v_grenade",      0.0f },
		{ "v_satchel",      0.0f },
		{ "v_tripmine",     0.0f },
		{ "v_squeak",       0.0f },
	};

	if( szModel && szModel[0] )
	{
		for( int i = 0; i < (int)( sizeof( kOverrides ) / sizeof( kOverrides[0] ) ); i++ )
		{
			if( strstr( szModel, kOverrides[i].szSubstr ) && kOverrides[i].flSeconds > 0.0f )
				return kOverrides[i].flSeconds;
		}
	}

	return Player_GetModelSeqDuration( szModel, iHolsterAnim, SWITCH_HOLSTER_TIME );
}
static void StartDelayedSwitch( CBasePlayer *pPlayer, CBasePlayerItem *pItem )
{
	int slot = PendingSwitchSlot( pPlayer );

	// Ya se esta guardando un arma: solo cambia el destino (sin repetir animacion ni sonido)
	if( g_pPendingSwitchItem[slot] )
	{
		g_pPendingSwitchItem[slot] = pItem;
		return;
	}

	string_t oldViewModel = pPlayer->pev->viewmodel;
	string_t oldWeaponModel = pPlayer->pev->weaponmodel;
	int oldAnim = pPlayer->pev->weaponanim;
	CBasePlayerItem *pActive = pPlayer->m_pActiveItem;

	// -1 = "el arma no puso ninguna animacion en su Holster()"
	pPlayer->pev->weaponanim = -1;
	pActive->Holster();
	int iHolsterAnim = pPlayer->pev->weaponanim;

	pPlayer->pev->viewmodel = oldViewModel;
	pPlayer->pev->weaponmodel = oldWeaponModel;

	// Armas sin Holster propio (pistola, mp5...): buscar la secuencia "holster" en el v_*.mdl
	if( iHolsterAnim < 0 && oldViewModel )
		iHolsterAnim = LookupViewModelSequence( STRING( oldViewModel ), "holster" );

	if( iHolsterAnim >= 0 )
	{
		// Se envia SIEMPRE al cliente: con prediccion, SendWeaponAnim() la puede omitir
		// (skiplocal) porque el cliente no sabe que el cambio esta retrasado.
		pPlayer->pev->weaponanim = iHolsterAnim;
		MESSAGE_BEGIN( MSG_ONE, SVC_WEAPONANIM, NULL, pPlayer->pev );
			WRITE_BYTE( iHolsterAnim );
			WRITE_BYTE( pActive->pev->body );
		MESSAGE_END();
	}
	else
	{
		pPlayer->pev->weaponanim = oldAnim;
	}

	// Sonido de desequipar para TODAS las armas (CHAN_AUTO: no corta otros sonidos)
	EMIT_SOUND( ENT( pPlayer->pev ), CHAN_AUTO, "common/desequipar.wav", 1.0f, ATTN_NORM );

	// Mientras se guarda, el arma vieja no debe "despertar" ni poner su animacion idle.
	// Cada arma pone su propio tiempo en Holster() (algunas 0.5s, menos que el cambio),
	// asi que lo fijamos aqui por encima del tiempo de cambio.
float flHolsterTime = 0.04f;
	if( iHolsterAnim >= 0 && oldViewModel )
	{
		flHolsterTime = Player_GetHolsterSeconds( STRING( oldViewModel ), iHolsterAnim );
		if( flHolsterTime < 0.08f )
			flHolsterTime = 0.08f;
		if( flHolsterTime > 1.50f )
			flHolsterTime = 1.50f;
	}

	pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + flHolsterTime;
	CBasePlayerWeapon *pOld = (CBasePlayerWeapon *)pPlayer->m_pActiveItem->GetWeaponPtr();
	if( pOld )
		pOld->m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 2.0f;

	g_pPendingSwitchItem[slot] = pItem;
	g_flPendingSwitchTime[slot] = gpGlobals->time + flHolsterTime;
}

// Global Savedata for player
TYPEDESCRIPTION	CBasePlayer::m_playerSaveData[] =
{
	DEFINE_FIELD( CBasePlayer, m_flFlashLightTime, FIELD_TIME ),
	DEFINE_FIELD( CBasePlayer, m_iFlashBattery, FIELD_INTEGER ),

	DEFINE_FIELD( CBasePlayer, m_afButtonLast, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_afButtonPressed, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_afButtonReleased, FIELD_INTEGER ),

	DEFINE_ARRAY( CBasePlayer, m_rgItems, FIELD_INTEGER, MAX_ITEMS ),
	DEFINE_FIELD( CBasePlayer, m_afPhysicsFlags, FIELD_INTEGER ),

	DEFINE_FIELD( CBasePlayer, m_flTimeStepSound, FIELD_TIME ),
	DEFINE_FIELD( CBasePlayer, m_flTimeWeaponIdle, FIELD_TIME ),
	DEFINE_FIELD( CBasePlayer, m_flSwimTime, FIELD_TIME ),
	DEFINE_FIELD( CBasePlayer, m_flDuckTime, FIELD_TIME ),
	DEFINE_FIELD( CBasePlayer, m_flWallJumpTime, FIELD_TIME ),

	DEFINE_FIELD( CBasePlayer, m_flSuitUpdate, FIELD_TIME ),
	DEFINE_ARRAY( CBasePlayer, m_rgSuitPlayList, FIELD_INTEGER, CSUITPLAYLIST ),
	DEFINE_FIELD( CBasePlayer, m_iSuitPlayNext, FIELD_INTEGER ),
	DEFINE_ARRAY( CBasePlayer, m_rgiSuitNoRepeat, FIELD_INTEGER, CSUITNOREPEAT ),
	DEFINE_ARRAY( CBasePlayer, m_rgflSuitNoRepeatTime, FIELD_TIME, CSUITNOREPEAT ),
	DEFINE_FIELD( CBasePlayer, m_lastDamageAmount, FIELD_INTEGER ),

	DEFINE_ARRAY( CBasePlayer, m_rgpPlayerItems, FIELD_CLASSPTR, MAX_ITEM_TYPES ),
	DEFINE_FIELD( CBasePlayer, m_pActiveItem, FIELD_CLASSPTR ),
	DEFINE_FIELD( CBasePlayer, m_pLastItem, FIELD_CLASSPTR ),

	DEFINE_ARRAY( CBasePlayer, m_rgAmmo, FIELD_INTEGER, MAX_AMMO_SLOTS ),
	DEFINE_FIELD( CBasePlayer, m_idrowndmg, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_idrownrestored, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_tSneaking, FIELD_TIME ),

	DEFINE_FIELD( CBasePlayer, m_iTrain, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_bitsHUDDamage, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_flFallVelocity, FIELD_FLOAT ),
	DEFINE_FIELD( CBasePlayer, m_iTargetVolume, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_iWeaponVolume, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_iExtraSoundTypes, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_iWeaponFlash, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_fLongJump, FIELD_BOOLEAN ),
	DEFINE_FIELD( CBasePlayer, m_fInitHUD, FIELD_BOOLEAN ),
	DEFINE_FIELD( CBasePlayer, m_tbdPrev, FIELD_TIME ),

	DEFINE_FIELD( CBasePlayer, m_pTank, FIELD_EHANDLE ),
	DEFINE_FIELD( CBasePlayer, m_iHideHUD, FIELD_INTEGER ),
	DEFINE_FIELD( CBasePlayer, m_iFOV, FIELD_INTEGER ),

	//DEFINE_FIELD( CBasePlayer, m_fDeadTime, FIELD_FLOAT ), // only used in multiplayer games
	//DEFINE_FIELD( CBasePlayer, m_fGameHUDInitialized, FIELD_INTEGER ), // only used in multiplayer games
	//DEFINE_FIELD( CBasePlayer, m_flStopExtraSoundTime, FIELD_TIME ),
	//DEFINE_FIELD( CBasePlayer, m_fKnownItem, FIELD_INTEGER ), // reset to zero on load
	//DEFINE_FIELD( CBasePlayer, m_iPlayerSound, FIELD_INTEGER ),	// Don't restore, set in Precache()
	//DEFINE_FIELD( CBasePlayer, m_pentSndLast, FIELD_EDICT ),	// Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_flSndRoomtype, FIELD_FLOAT ),	// Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_flSndRange, FIELD_FLOAT ),	// Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_fNewAmmo, FIELD_INTEGER ), // Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_flgeigerRange, FIELD_FLOAT ),	// Don't restore, reset in Precache()
	//DEFINE_FIELD( CBasePlayer, m_flgeigerDelay, FIELD_FLOAT ),	// Don't restore, reset in Precache()
	//DEFINE_FIELD( CBasePlayer, m_igeigerRangePrev, FIELD_FLOAT ),	// Don't restore, reset in Precache()
	//DEFINE_FIELD( CBasePlayer, m_iStepLeft, FIELD_INTEGER ), // Don't need to restore
	//DEFINE_ARRAY( CBasePlayer, m_szTextureName, FIELD_CHARACTER, CBTEXTURENAMEMAX ), // Don't need to restore
	//DEFINE_FIELD( CBasePlayer, m_chTextureType, FIELD_CHARACTER ), // Don't need to restore
	//DEFINE_FIELD( CBasePlayer, m_fNoPlayerSound, FIELD_BOOLEAN ), // Don't need to restore, debug
	//DEFINE_FIELD( CBasePlayer, m_iUpdateTime, FIELD_INTEGER ), // Don't need to restore
	//DEFINE_FIELD( CBasePlayer, m_iClientHealth, FIELD_INTEGER ), // Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_iClientBattery, FIELD_INTEGER ), // Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_iClientHideHUD, FIELD_INTEGER ), // Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_fWeapon, FIELD_BOOLEAN ),  // Don't restore, client needs reset
	//DEFINE_FIELD( CBasePlayer, m_nCustomSprayFrames, FIELD_INTEGER ), // Don't restore, depends on server message after spawning and only matters in multiplayer
	//DEFINE_FIELD( CBasePlayer, m_vecAutoAim, FIELD_VECTOR ), // Don't save/restore - this is recomputed
	//DEFINE_ARRAY( CBasePlayer, m_rgAmmoLast, FIELD_INTEGER, MAX_AMMO_SLOTS ), // Don't need to restore
	//DEFINE_FIELD( CBasePlayer, m_fOnTarget, FIELD_BOOLEAN ), // Don't need to restore
	//DEFINE_FIELD( CBasePlayer, m_nCustomSprayFrames, FIELD_INTEGER ), // Don't need to restore
};	

int giPrecacheGrunt = 0;
int gmsgShake = 0;
int gmsgFade = 0;
int gmsgSelAmmo = 0;
int gmsgFlashlight = 0;
int gmsgFlashBattery = 0;
int gmsgResetHUD = 0;
int gmsgInitHUD = 0;
int gmsgShowGameTitle = 0;
int gmsgCurWeapon = 0;
int gmsgHealth = 0;
int gmsgDamage = 0;
int gmsgBattery = 0;
int gmsgTrain = 0;
int gmsgLogo = 0;
int gmsgWeaponList = 0;
int gmsgAmmoX = 0;
int gmsgHudText = 0;
int gmsgDeathMsg = 0;
int gmsgScoreInfo = 0;
int gmsgTeamInfo = 0;
int gmsgTeamScore = 0;
int gmsgGameMode = 0;
int gmsgMOTD = 0;
int gmsgServerName = 0;
int gmsgAmmoPickup = 0;
int gmsgWeapPickup = 0;
int gmsgItemPickup = 0;
int gmsgHideWeapon = 0;
int gmsgSetCurWeap = 0;
int gmsgSayText = 0;
int gmsgTextMsg = 0;
int gmsgSetFOV = 0;
int gmsgShowMenu = 0;
int gmsgGeigerRange = 0;
int gmsgTeamNames = 0;

int gmsgStatusText = 0;
int gmsgStatusValue = 0;

void LinkUserMessages( void )
{
	// Already taken care of?
	if( gmsgSelAmmo )
	{
		return;
	}

	gmsgSelAmmo = REG_USER_MSG( "SelAmmo", sizeof(SelAmmo) );
	gmsgCurWeapon = REG_USER_MSG( "CurWeapon", 3 );
	gmsgGeigerRange = REG_USER_MSG( "Geiger", 1 );
	gmsgFlashlight = REG_USER_MSG( "Flashlight", 2 );
	gmsgFlashBattery = REG_USER_MSG( "FlashBat", 1 );
	gmsgHealth = REG_USER_MSG( "Health", 1 );
	gmsgDamage = REG_USER_MSG( "Damage", 12 );
	gmsgBattery = REG_USER_MSG( "Battery", 2);
	gmsgTrain = REG_USER_MSG( "Train", 1 );
	//gmsgHudText = REG_USER_MSG( "HudTextPro", -1 );
	gmsgHudText = REG_USER_MSG( "HudText", -1 ); // we don't use the message but 3rd party addons may!
	gmsgSayText = REG_USER_MSG( "SayText", -1 );
	gmsgTextMsg = REG_USER_MSG( "TextMsg", -1 );
	gmsgWeaponList = REG_USER_MSG( "WeaponList", -1 );
	gmsgResetHUD = REG_USER_MSG( "ResetHUD", 1 );		// called every respawn
	gmsgInitHUD = REG_USER_MSG( "InitHUD", 0 );		// called every time a new player joins the server
	gmsgShowGameTitle = REG_USER_MSG( "GameTitle", 1 );
	gmsgDeathMsg = REG_USER_MSG( "DeathMsg", -1 );
	gmsgScoreInfo = REG_USER_MSG( "ScoreInfo", 9 );
	gmsgTeamInfo = REG_USER_MSG( "TeamInfo", -1 );  // sets the name of a player's team
	gmsgTeamScore = REG_USER_MSG( "TeamScore", -1 );  // sets the score of a team on the scoreboard
	gmsgGameMode = REG_USER_MSG( "GameMode", 1 );
	gmsgMOTD = REG_USER_MSG( "MOTD", -1 );
	gmsgServerName = REG_USER_MSG( "ServerName", -1 );
	gmsgAmmoPickup = REG_USER_MSG( "AmmoPickup", 2 );
	gmsgWeapPickup = REG_USER_MSG( "WeapPickup", 1 );
	gmsgItemPickup = REG_USER_MSG( "ItemPickup", -1 );
	gmsgHideWeapon = REG_USER_MSG( "HideWeapon", 1 );
	gmsgSetFOV = REG_USER_MSG( "SetFOV", 1 );
	gmsgShowMenu = REG_USER_MSG( "ShowMenu", -1 );
	gmsgShake = REG_USER_MSG( "ScreenShake", sizeof(ScreenShake) );
	gmsgFade = REG_USER_MSG( "ScreenFade", sizeof(ScreenFade) );
	gmsgAmmoX = REG_USER_MSG( "AmmoX", 2 );
	gmsgTeamNames = REG_USER_MSG( "TeamNames", -1 );

	gmsgStatusText = REG_USER_MSG( "StatusText", -1 );
	gmsgStatusValue = REG_USER_MSG( "StatusValue", 3 );
}

LINK_ENTITY_TO_CLASS( player, CBasePlayer )

void CBasePlayer::Pain( void )
{
	if ( RANDOM_LONG( 0, 100 ) > 40 ) // 60% de probabilidad de quedarse callado ("de vez en cuando")
		return;

	switch ( RANDOM_LONG( 0, 2 ) ) // Cambia el 2 si pones más audios (ej. 4 para 5 audios)
	{
		case 0: EMIT_SOUND( ENT( pev ), CHAN_VOICE, "gordon/pain1.wav", 1, ATTN_NORM ); break;
		case 1: EMIT_SOUND( ENT( pev ), CHAN_VOICE, "gordon/pain2.wav", 1, ATTN_NORM ); break;
		case 2: EMIT_SOUND( ENT( pev ), CHAN_VOICE, "gordon/pain3.wav", 1, ATTN_NORM ); break;
	}
}

Vector VecVelocityForDamage( float flDamage )
{
	Vector vec( RANDOM_FLOAT( -100, 100 ), RANDOM_FLOAT( -100, 100 ), RANDOM_FLOAT( 200, 300 ) );

	if( flDamage > -50 )
		vec = vec * 0.7f;
	else if( flDamage > -200 )
		vec = vec * 2;
	else
		vec = vec * 10;

	return vec;
}

#if 0 
static void ThrowGib( entvars_t *pev, char *szGibModel, float flDamage )
{
	edict_t *pentNew = CREATE_ENTITY();
	entvars_t *pevNew = VARS( pentNew );

	pevNew->origin = pev->origin;
	SET_MODEL( ENT( pevNew ), szGibModel );
	UTIL_SetSize( pevNew, g_vecZero, g_vecZero );

	pevNew->velocity = VecVelocityForDamage( flDamage );
	pevNew->movetype = MOVETYPE_BOUNCE;
	pevNew->solid = SOLID_NOT;
	pevNew->avelocity.x = RANDOM_FLOAT( 0, 600 );
	pevNew->avelocity.y = RANDOM_FLOAT( 0, 600 );
	pevNew->avelocity.z = RANDOM_FLOAT( 0, 600 );
	CHANGE_METHOD( ENT( pevNew ), em_think, SUB_Remove );
	pevNew->ltime = gpGlobals->time;
	pevNew->nextthink = gpGlobals->time + RANDOM_FLOAT( 10, 20 );
	pevNew->frame = 0;
	pevNew->flags = 0;
}

static void ThrowHead( entvars_t *pev, char *szGibModel, floatflDamage )
{
	SET_MODEL( ENT( pev ), szGibModel );
	pev->frame = 0;
	pev->nextthink = -1;
	pev->movetype = MOVETYPE_BOUNCE;
	pev->takedamage = DAMAGE_NO;
	pev->solid = SOLID_NOT;
	pev->view_ofs = Vector( 0, 0, 8 );
	UTIL_SetSize( pev, Vector( -16, -16, 0 ), Vector( 16, 16, 56 ) );
	pev->velocity = VecVelocityForDamage( flDamage );
	pev->avelocity = RANDOM_FLOAT( -1, 1 ) * Vector( 0, 600, 0 );
	pev->origin.z -= 24;
	ClearBits( pev->flags, FL_ONGROUND );
}
#endif

int TrainSpeed( int iSpeed, int iMax )
{
	float fSpeed, fMax;
	int iRet = 0;

	fMax = (float)iMax;
	fSpeed = iSpeed;

	fSpeed = fSpeed / fMax;

	if( iSpeed < 0 )
		iRet = TRAIN_BACK;
	else if( iSpeed == 0.0f )
		iRet = TRAIN_NEUTRAL;
	else if( fSpeed < 0.33f )
		iRet = TRAIN_SLOW;
	else if( fSpeed < 0.66f )
		iRet = TRAIN_MEDIUM;
	else
		iRet = TRAIN_FAST;

	return iRet;
}

void CBasePlayer::DeathSound( void )
{
	// water death sounds
	/*
	if( pev->waterlevel == 3 )
	{
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/h2odeath.wav", 1, ATTN_NONE );
		return;
	}
	*/

	// temporarily using pain sounds for death sounds
		switch( RANDOM_LONG( 1, 7 ) )
	{
	case 1:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_pain5.wav", 1, ATTN_NORM );
		break;
	case 2:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_pain6.wav", 1, ATTN_NORM );
		break;
	case 3:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_pain7.wav", 1, ATTN_NORM );
		break;
	case 4:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_die1.wav", 1, ATTN_NORM );
		break;
	case 5:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_die2.wav", 1, ATTN_NORM );
		break;
	case 6:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "gordon/death1.wav", 1, ATTN_NORM );
		break;
	case 7:
		EMIT_SOUND( ENT( pev ), CHAN_VOICE, "gordon/death2.wav", 1, ATTN_NORM );
		break;
	}

	// play one of the suit death alarms
	EMIT_GROUPNAME_SUIT( ENT( pev ), "HEV_DEAD" );
}

// override takehealth
// bitsDamageType indicates type of damage healed. 
int CBasePlayer::TakeHealth( float flHealth, int bitsDamageType )
{
	return CBaseMonster::TakeHealth( flHealth, bitsDamageType );
}

Vector CBasePlayer::GetGunPosition()
{
	//UTIL_MakeVectors( pev->v_angle );
	//m_HackedGunPos = pev->view_ofs;
	Vector origin;

	origin = pev->origin + pev->view_ofs;

	return origin;
}

//=========================================================
// TraceAttack
//=========================================================
void CBasePlayer::TraceAttack( entvars_t *pevAttacker, float flDamage, Vector vecDir, TraceResult *ptr, int bitsDamageType )
{
	if( pev->takedamage )
	{
		m_LastHitGroup = ptr->iHitgroup;

		switch( ptr->iHitgroup )
		{
		case HITGROUP_GENERIC:
			break;
		case HITGROUP_HEAD:
			flDamage *= gSkillData.plrHead;
			break;
		case HITGROUP_CHEST:
			flDamage *= gSkillData.plrChest;
			break;
		case HITGROUP_STOMACH:
			flDamage *= gSkillData.plrStomach;
			break;
		case HITGROUP_LEFTARM:
		case HITGROUP_RIGHTARM:
			flDamage *= gSkillData.plrArm;
			break;
		case HITGROUP_LEFTLEG:
		case HITGROUP_RIGHTLEG:
			flDamage *= gSkillData.plrLeg;
			break;
		default:
			break;
		}

		SpawnBlood( ptr->vecEndPos, BloodColor(), flDamage );// a little surface blood.
		TraceBleed( flDamage, vecDir, ptr, bitsDamageType );
		AddMultiDamage( pevAttacker, this, flDamage, bitsDamageType );
	}
}

/*
	Take some damage.  
	NOTE: each call to TakeDamage with bitsDamageType set to a time-based damage
	type will cause the damage time countdown to be reset.  Thus the ongoing effects of poison, radiation
	etc are implemented with subsequent calls to TakeDamage using DMG_GENERIC.
*/

#define ARMOR_RATIO	0.2	// Armor Takes 80% of the damage
#define ARMOR_BONUS	0.5	// Each Point of Armor is work 1/x points of health

int CBasePlayer::TakeDamage( entvars_t *pevInflictor, entvars_t *pevAttacker, float flDamage, int bitsDamageType )
{
	// have suit diagnose the problem - ie: report damage type
	int bitsDamage = bitsDamageType;
	int ffound = TRUE;
	int fmajor;
	int fcritical;
	int fTookDamage;
	int ftrivial;
	float flRatio;
	float flBonus;
	float flHealthPrev = pev->health;
	float flArmorPrev = pev->armorvalue;

	flBonus = ARMOR_BONUS;
	flRatio = ARMOR_RATIO;

	if( ( bitsDamageType & DMG_BLAST ) && g_pGameRules->IsMultiplayer() )
	{
		// blasts damage armor more.
		flBonus *= 2;
	}

	// Already dead
	if( !IsAlive() )
		return 0;

	// go take the damage first
	CBaseEntity *pAttacker = CBaseEntity::Instance( pevAttacker );

	if( !g_pGameRules->FPlayerCanTakeDamage( this, pAttacker ) )
	{
		// Refuse the damage
		return 0;
	}

	// Inmortalidad (respawn) y Escudo (+escudo) usan timers propios, sin tocar FL_GODMODE
	{
		int iProtSlot = PendingSwitchSlot( this );
		if( gpGlobals->time < g_flImmortalEndTime[iProtSlot] || gpGlobals->time < g_flShieldEndTime[iProtSlot] )
			return 0;
	}

	// keep track of amount of damage last sustained
	m_lastDamageAmount = (int)flDamage;

	// Armor. 
	if( !( pev->flags & FL_GODMODE ) && pev->armorvalue && !( bitsDamageType & ( DMG_FALL | DMG_DROWN ) ) )// armor doesn't protect against fall or drown damage!
	{
		float flNew = flDamage * flRatio;

		float flArmor;

		flArmor = ( flDamage - flNew ) * flBonus;

		// Does this use more armor than we have?
		if( flArmor >= pev->armorvalue )
		{
			flArmor = pev->armorvalue;
			flArmor *= ( 1 / flBonus );
			flNew = flDamage - flArmor;
			pev->armorvalue = 0;
			EMIT_SOUND( ENT(pev), CHAN_AUTO, "player/gordon/armor_empty.wav", 1.0f, ATTN_NONE );
		}
		else
			pev->armorvalue -= flArmor;

		flDamage = flNew;
	}

	// this cast to INT is critical!!! If a player ends up with 0.5 health, the engine will get that
	// as an int (zero) and think the player is dead! (this will incite a clientside screentilt, etc)
	fTookDamage = CBaseMonster::TakeDamage( pevInflictor, pevAttacker, flDamage >= 0.0f ? floor(flDamage) : ceil(flDamage), bitsDamageType );
    if( fTookDamage )
	{
		int slot = PendingSwitchSlot( this );
		g_flPlayerLastDamage[slot] = gpGlobals->time;
		if( IsAlive() )
		{
			if( bitsDamageType & DMG_BURN )
			{
				static float s_flNextPainFire[33];
				if( slot >= 0 && slot < 33 && ( gpGlobals->time >= s_flNextPainFire[slot] || s_flNextPainFire[slot] > gpGlobals->time + 5.0f ) )
				{
					s_flNextPainFire[slot] = gpGlobals->time + 1.6f;
					EMIT_SOUND( ENT( pev ), CHAN_AUTO, "player/gordon/painfire.wav", 1.0f, ATTN_NORM );
				}
			}
			Player_TryTriggerCounter( this, pevInflictor, pevAttacker );
		}
	}
	// reset damage time countdown for each type of time based damage player just sustained
	{
		for( int i = 0; i < CDMG_TIMEBASED; i++ )
			if( bitsDamageType & ( DMG_PARALYZE << i ) )
				m_rgbTimeBasedDamage[i] = 0;
	}

	// tell director about it
	MESSAGE_BEGIN( MSG_SPEC, SVC_DIRECTOR );
		WRITE_BYTE( 9 );	// command length in bytes
		WRITE_BYTE( DRC_CMD_EVENT );	// take damage event
		WRITE_SHORT( ENTINDEX( this->edict() ) );	// index number of primary entity
		WRITE_SHORT( ENTINDEX( ENT( pevInflictor ) ) );	// index number of secondary entity
		WRITE_LONG( 5 );   // eventflags (priority and flags)
	MESSAGE_END();

	// how bad is it, doc?
	ftrivial = ( pev->health > 75 || m_lastDamageAmount < 5 );
	fmajor = ( m_lastDamageAmount > 25 );
	fcritical = ( pev->health < 30 );

	// handle all bits set in this damage message,
	// let the suit give player the diagnosis

	// UNDONE: add sounds for types of damage sustained (ie: burn, shock, slash )

	// UNDONE: still need to record damage and heal messages for the following types

		// DMG_BURN
		// DMG_FREEZE
		// DMG_BLAST
		// DMG_SHOCK

	m_bitsDamageType |= bitsDamage; // Save this so we can report it to the client
	m_bitsHUDDamage = -1;  // make sure the damage bits get resent

	while( fTookDamage && ( !ftrivial || ( bitsDamage & DMG_TIMEBASED ) ) && ffound && bitsDamage )
	{
		ffound = FALSE;

		if( bitsDamage & DMG_CLUB )
		{
			if( fmajor )
				SetSuitUpdate( "!HEV_DMG4", FALSE, SUIT_NEXT_IN_30SEC );	// minor fracture
			bitsDamage &= ~DMG_CLUB;
			ffound = TRUE;
		}
		if( bitsDamage & ( DMG_FALL | DMG_CRUSH ) )
		{
			if( fmajor )
				SetSuitUpdate( "!HEV_DMG5", FALSE, SUIT_NEXT_IN_30SEC );	// major fracture
			else
				SetSuitUpdate( "!HEV_DMG4", FALSE, SUIT_NEXT_IN_30SEC );	// minor fracture

			bitsDamage &= ~( DMG_FALL | DMG_CRUSH );
			ffound = TRUE;
		}

		if( bitsDamage & DMG_BULLET )
		{
			if( m_lastDamageAmount > 5 )
				SetSuitUpdate( "!HEV_DMG6", FALSE, SUIT_NEXT_IN_30SEC );	// blood loss detected
			//else
			//	SetSuitUpdate( "!HEV_DMG0", FALSE, SUIT_NEXT_IN_30SEC );	// minor laceration

			bitsDamage &= ~DMG_BULLET;
			ffound = TRUE;
		}

		if( bitsDamage & DMG_SLASH )
		{
			if( fmajor )
				SetSuitUpdate( "!HEV_DMG1", FALSE, SUIT_NEXT_IN_30SEC );	// major laceration
			else
				SetSuitUpdate( "!HEV_DMG0", FALSE, SUIT_NEXT_IN_30SEC );	// minor laceration

			bitsDamage &= ~DMG_SLASH;
			ffound = TRUE;
		}

		if( bitsDamage & DMG_SONIC )
		{
			if( fmajor )
				SetSuitUpdate( "!HEV_DMG2", FALSE, SUIT_NEXT_IN_1MIN );	// internal bleeding
			bitsDamage &= ~DMG_SONIC;
			ffound = TRUE;
		}

		if( bitsDamage & ( DMG_POISON | DMG_PARALYZE ) )
		{
			SetSuitUpdate( "!HEV_DMG3", FALSE, SUIT_NEXT_IN_1MIN );	// blood toxins detected
			bitsDamage &= ~( DMG_POISON | DMG_PARALYZE );
			ffound = TRUE;
		}

		if( bitsDamage & DMG_ACID )
		{
			SetSuitUpdate( "!HEV_DET1", FALSE, SUIT_NEXT_IN_1MIN );	// hazardous chemicals detected
			bitsDamage &= ~DMG_ACID;
			ffound = TRUE;
		}

		if( bitsDamage & DMG_NERVEGAS )
		{
			SetSuitUpdate( "!HEV_DET0", FALSE, SUIT_NEXT_IN_1MIN );	// biohazard detected
			bitsDamage &= ~DMG_NERVEGAS;
			ffound = TRUE;
		}

		if( bitsDamage & DMG_RADIATION )
		{
			SetSuitUpdate( "!HEV_DET2", FALSE, SUIT_NEXT_IN_1MIN );	// radiation detected
			bitsDamage &= ~DMG_RADIATION;
			ffound = TRUE;
		}
		if( bitsDamage & DMG_SHOCK )
		{
			bitsDamage &= ~DMG_SHOCK;
			ffound = TRUE;
		}
	}

	pev->punchangle.x = -2;

	if( fTookDamage && !ftrivial && fmajor && flHealthPrev >= 75 )
	{
		// first time we take major damage...
		// turn automedic on if not on
		SetSuitUpdate( "!HEV_MED1", FALSE, SUIT_NEXT_IN_30MIN );	// automedic on

		// give morphine shot if not given recently
		SetSuitUpdate( "!HEV_HEAL7", FALSE, SUIT_NEXT_IN_30MIN );	// morphine shot
	}

	if( fTookDamage && !ftrivial && fcritical && flHealthPrev < 75 )
	{
		// already took major damage, now it's critical...
		if( pev->health < 6 )
			SetSuitUpdate( "!HEV_HLTH3", FALSE, SUIT_NEXT_IN_10MIN );	// near death
		else if( pev->health < 20 )
			SetSuitUpdate( "!HEV_HLTH2", FALSE, SUIT_NEXT_IN_10MIN );	// health critical

		// give critical health warnings
		if( !RANDOM_LONG( 0, 3 ) && flHealthPrev < 50 )
			SetSuitUpdate( "!HEV_DMG7", FALSE, SUIT_NEXT_IN_5MIN ); //seek medical attention
	}

	// if we're taking time based damage, warn about its continuing effects
	if( fTookDamage && ( bitsDamageType & DMG_TIMEBASED ) && flHealthPrev < 75 )
	{
		if( flHealthPrev < 50 )
		{
			if( !RANDOM_LONG( 0, 3 ) )
				SetSuitUpdate( "!HEV_DMG7", FALSE, SUIT_NEXT_IN_5MIN ); //seek medical attention
		}
		else
			SetSuitUpdate( "!HEV_HLTH1", FALSE, SUIT_NEXT_IN_10MIN );	// health dropping
	}

// Efecto tinnitus + golpe visual por explosion muy cercana (solo si sigue vivo)
	if( fTookDamage && pev->health > 0.0f && ( bitsDamageType & DMG_BLAST ) && m_lastDamageAmount >= 15 && pevInflictor != NULL )
	{
		CBaseEntity *pInflictor = CBaseEntity::Instance( pevInflictor );
		Vector vecBlastOrg = pInflictor ? pInflictor->Center() : pevInflictor->origin;
		float flBlastDist = ( vecBlastOrg - pev->origin ).Length();

		if( flBlastDist <= 140.0f )
		{
			STOP_SOUND( ENT( pev ), CHAN_STATIC, "player/tinnitus.wav" );
			EMIT_SOUND( ENT( pev ), CHAN_STATIC, "player/tinnitus.wav", 0.55f, ATTN_NONE );
			UTIL_ScreenFade( this, Vector( 255, 240, 220 ), 0.65f, 0.08f, 95, FFADE_IN );
			UTIL_ScreenShake( pev->origin, 8.0f, 120.0f, 1.2f, 256.0f );
			pev->punchangle.x = -5.0f;
			pev->punchangle.z = RANDOM_LONG( 0, 1 ) ? 4.0f : -4.0f;
		}
	}

	return fTookDamage;
}

//=========================================================
// PackDeadPlayerItems - call this when a player dies to
// pack up the appropriate weapons and ammo items, and to
// destroy anything that shouldn't be packed.
//
// This is pretty brute force :(
//=========================================================
void CBasePlayer::PackDeadPlayerItems( void )
{
	int iWeaponRules;
	int iAmmoRules;
	int i, j;
	CBasePlayerWeapon *rgpPackWeapons[MAX_WEAPONS] = {0,};
	int iPackAmmo[MAX_AMMO_SLOTS];
	int iPW = 0;// index into packweapons array
	int iPA = 0;// index into packammo array

	memset( iPackAmmo, -1, sizeof(iPackAmmo) );

	// get the game rules
	iWeaponRules = g_pGameRules->DeadPlayerWeapons( this );
	iAmmoRules = g_pGameRules->DeadPlayerAmmo( this );

	if( iWeaponRules == GR_PLR_DROP_GUN_NO && iAmmoRules == GR_PLR_DROP_AMMO_NO )
	{
		// nothing to pack. Remove the weapons and return. Don't call create on the box!
		RemoveAllItems( TRUE );
		return;
	}

	// go through all of the weapons and make a list of the ones to pack
	for( i = 0; i < MAX_ITEM_TYPES && iPW < MAX_WEAPONS; i++ )
	{
		if( m_rgpPlayerItems[i] )
		{
			// there's a weapon here. Should I pack it?
			CBasePlayerItem *pPlayerItem = m_rgpPlayerItems[i];

			while( pPlayerItem && iPW < MAX_WEAPONS )
			{
				switch( iWeaponRules )
				{
				case GR_PLR_DROP_GUN_ACTIVE:
					if( m_pActiveItem && pPlayerItem == m_pActiveItem )
					{
						// this is the active item. Pack it.
						rgpPackWeapons[iPW] = (CBasePlayerWeapon *)pPlayerItem;
					}
					break;
				case GR_PLR_DROP_GUN_ALL:
					rgpPackWeapons[iPW] = (CBasePlayerWeapon *)pPlayerItem;
					break;
				default:
					break;
				}

				if( rgpPackWeapons[iPW] )
				{
					// complete the reload.
					j = Q_min( rgpPackWeapons[iPW]->iMaxClip() - rgpPackWeapons[iPW]->m_iClip, m_rgAmmo[rgpPackWeapons[iPW]->m_iPrimaryAmmoType] );

					// Add them to the clip
					rgpPackWeapons[iPW]->m_iClip += j;
					m_rgAmmo[rgpPackWeapons[iPW]->m_iPrimaryAmmoType] -= j;
					iPW++;
				}
				pPlayerItem = pPlayerItem->m_pNext;
			}
		}
	}

	// now go through ammo and make a list of which types to pack.
	if( iAmmoRules != GR_PLR_DROP_AMMO_NO )
	{
		for( i = 0; i < MAX_AMMO_SLOTS; i++ )
		{
			if( m_rgAmmo[i] > 0 )
			{
				// player has some ammo of this type.
				switch( iAmmoRules )
				{
				case GR_PLR_DROP_AMMO_ALL:
					iPackAmmo[iPA++] = i;
					break;
				case GR_PLR_DROP_AMMO_ACTIVE:
					if( m_pActiveItem && i == m_pActiveItem->PrimaryAmmoIndex() ) 
					{
						// this is the primary ammo type for the active weapon
						iPackAmmo[iPA++] = i;
					}
					else if( m_pActiveItem && i == m_pActiveItem->SecondaryAmmoIndex() ) 
					{
						// this is the secondary ammo type for the active weapon
						iPackAmmo[iPA++] = i;
					}
					break;
				default:
					break;
				}
			}
		}
	}
	// create a box to pack the stuff into.
	CWeaponBox *pWeaponBox = (CWeaponBox *)CBaseEntity::Create( "weaponbox", pev->origin, pev->angles, edict() );

	pWeaponBox->pev->angles.x = 0;// don't let weaponbox tilt.
	pWeaponBox->pev->angles.z = 0;

	pWeaponBox->SetThink( &CWeaponBox::Kill );
	pWeaponBox->pev->nextthink = gpGlobals->time + 120;

	// back these two lists up to their first elements
	iPA = 0;
	iPW = 0;

	if( g_pGameRules->IsBustingGame())
	{
		while( rgpPackWeapons[iPW] )
		{
			// weapon unhooked from the player. Pack it into der box.
			if( FClassnameIs( rgpPackWeapons[iPW]->pev, "weapon_egon" ))
			{
				pWeaponBox->PackWeapon( rgpPackWeapons[iPW] );
				SET_MODEL( pWeaponBox->edict(), "models/w_egon.mdl" );
				pWeaponBox->pev->velocity = g_vecZero;
				pWeaponBox->pev->renderfx = kRenderFxGlowShell;
				pWeaponBox->pev->renderamt = 25;
				pWeaponBox->pev->rendercolor = Vector( 0, 75, 250 );
				break;
			}
			iPW++;
		}
	}
	else
	{
		bool bPackItems = true;
		if ( iAmmoRules == GR_PLR_DROP_AMMO_ACTIVE && iWeaponRules == GR_PLR_DROP_GUN_ACTIVE )
		{
			if ( rgpPackWeapons[0] == NULL
				|| ( FClassnameIs( rgpPackWeapons[0]->pev, "weapon_satchel" ) && ( iPackAmmo[0] == -1 || ( m_rgAmmo[iPackAmmo[0]] == 0 ) ) ) )
			{
				bPackItems = false;
			}
		}

		if ( bPackItems )
		{
			// pack the ammo
			while( iPackAmmo[iPA] != -1 )
			{
				pWeaponBox->PackAmmo( MAKE_STRING( CBasePlayerItem::AmmoInfoArray[iPackAmmo[iPA]].pszName ), m_rgAmmo[iPackAmmo[iPA]] );
				iPA++;
			}

			// now pack all of the items in the lists
			while( rgpPackWeapons[iPW] )
			{
				// weapon unhooked from the player. Pack it into der box.
				pWeaponBox->PackWeapon( rgpPackWeapons[iPW] );

				iPW++;
			}
		}

		pWeaponBox->pev->velocity = pev->velocity * 1.2f;// weaponbox has player's velocity, then some.
	}
	RemoveAllItems( TRUE );// now strip off everything that wasn't handled by the code above.
}

void CBasePlayer::RemoveAllItems( BOOL removeSuit )
{
	int i;
	CBasePlayerItem *pPendingItem;

	ClearPendingSwitch( this );

	if( m_pActiveItem )
	{
		ResetAutoaim();
		m_pActiveItem->Holster();
		m_pActiveItem = NULL;
	}

	m_pLastItem = NULL;

	if( m_pTank != 0 )
		m_pTank->Use( this, this, USE_OFF, 0 );

	m_iTrain = TRAIN_NEW; // turn off train

	for( i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		m_pActiveItem = m_rgpPlayerItems[i];
		m_rgpPlayerItems[i] = NULL;
		while( m_pActiveItem )
		{
			pPendingItem = m_pActiveItem->m_pNext; 
			m_pActiveItem->Drop();
			m_pActiveItem = pPendingItem;
		}
	}
	m_pActiveItem = NULL;

	pev->viewmodel = 0;
	pev->weaponmodel = 0;

	if( removeSuit )
		pev->weapons = 0;
	else
		pev->weapons &= ~WEAPON_ALLWEAPONS;

	// Turn off flashlight
	if (removeSuit)
		ClearBits( pev->effects, EF_DIMLIGHT );

	for( i = 0; i < MAX_AMMO_SLOTS; i++ )
		m_rgAmmo[i] = 0;

	if( satchelfix.value )
		DeactivateSatchels( this );

	UpdateClientData();

	// send Selected Weapon Message to our client
	MESSAGE_BEGIN( MSG_ONE, gmsgCurWeapon, NULL, pev );
		WRITE_BYTE( 0 );
		WRITE_BYTE( 0 );
		WRITE_BYTE( 0 );
	MESSAGE_END();
}

/*
 * GLOBALS ASSUMED SET:  g_ulModelIndexPlayer
 *
 * ENTITY_METHOD(PlayerDie)
 */
entvars_t *g_pevLastInflictor;  // Set in combat.cpp.  Used to pass the damage inflictor for death messages.
				// Better solution:  Add as parameter to all Killed() functions.

void CBasePlayer::Killed( entvars_t *pevAttacker, int iGib )
{
	CSound *pSound;
	int iDeathSlot = PendingSwitchSlot( this );
	BOOL bDiedDrowned = g_bDiedDrowned[iDeathSlot];
	BOOL bWillGib = ( ( pev->health < -40 && iGib != GIB_NEVER ) || iGib == GIB_ALWAYS ) ? TRUE : FALSE;
	g_bDiedDrowned[iDeathSlot] = FALSE;

	ResetSprintAndRegen( this );
	g_flShieldCooldownEnd[iDeathSlot] = gpGlobals->time + SHIELD_COOLDOWN;
	g_bShieldBtnShown[iDeathSlot] = FALSE;
	STOP_SOUND( ENT( pev ), CHAN_STATIC, "player/tinnitus.wav" );
	STOP_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/sonic_drown.wav" );

	// Oculta botones tactiles al morir
	CLIENT_COMMAND( edict(), "_death_hide_buttons\n" );

	if( bDiedDrowned && !bWillGib )
	{
		CLIENT_COMMAND( edict(), "_gameover_drown\n" );
	}
	else
	{
		EMIT_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/gameover.wav", 1.0f, ATTN_NONE );
		CLIENT_COMMAND( edict(), bWillGib ? "_gameover_brutal\n" : "_gameover_normal\n" );
	}

	// Holster weapon immediately, to allow it to cleanup
	if( m_pActiveItem )
		m_pActiveItem->Holster();

	g_pGameRules->PlayerKilled( this, pevAttacker, g_pevLastInflictor );

	if( m_pTank != 0 )
		m_pTank->Use( this, this, USE_OFF, 0 );

	// this client isn't going to be thinking for a while, so reset the sound until they respawn
	pSound = CSoundEnt::SoundPointerForIndex( CSoundEnt::ClientSoundIndex( edict() ) );
	{
		if( pSound )
		{
			pSound->Reset();
		}
	}

	SetAnimation( PLAYER_DIE );

	m_flRespawnTimer = 0;

	pev->modelindex = g_ulModelIndexPlayer;    // don't use eyes

	pev->deadflag = DEAD_DYING;
	pev->movetype = MOVETYPE_TOSS;
	ClearBits( pev->flags, FL_ONGROUND );
	if( pev->velocity.z < 10 )
		pev->velocity.z += RANDOM_FLOAT( 0, 300 );

	// clear out the suit message cache so we don't keep chattering
	SetSuitUpdate( NULL, FALSE, 0 );

	// send "health" update message to zero
	m_iClientHealth = 0;
	MESSAGE_BEGIN( MSG_ONE, gmsgHealth, NULL, pev );
		WRITE_BYTE( m_iClientHealth );
	MESSAGE_END();

	// Tell Ammo Hud that the player is dead
	MESSAGE_BEGIN( MSG_ONE, gmsgCurWeapon, NULL, pev );
		WRITE_BYTE( 0 );
		WRITE_BYTE( 0XFF );
		WRITE_BYTE( 0xFF );
	MESSAGE_END();

	// reset FOV
	pev->fov = m_iFOV = m_iClientFOV = 0;

	MESSAGE_BEGIN( MSG_ONE, gmsgSetFOV, NULL, pev );
		WRITE_BYTE( 0 );
	MESSAGE_END();

	// UNDONE: Put this in, but add FFADE_PERMANENT and make fade time 8.8 instead of 4.12
	// UTIL_ScreenFade( edict(), Vector( 128, 0, 0 ), 6, 15, 255, FFADE_OUT | FFADE_MODULATE );

	if( g_pGameRules->IsMultiplayer())
		pev->solid = SOLID_NOT;

	if( bWillGib )
	{
		pev->solid = SOLID_NOT;
		GibMonster();	// This clears pev->model
		pev->effects |= EF_NODRAW;

		// Temblor fuerte de 2 segundos al explotar en pedazos
		if( gmsgShake )
		{
			unsigned short usAmp  = (unsigned short)Q_min( (int)( 14.5f * 4096.0f ), 65535 );
			unsigned short usDur  = (unsigned short)Q_min( (int)( 2.0f  * 4096.0f ), 65535 );
			unsigned short usFreq = (unsigned short)Q_min( (int)( 140.0f * 256.0f ), 65535 );

			MESSAGE_BEGIN( MSG_ONE, gmsgShake, NULL, pev );
				WRITE_SHORT( usAmp );
				WRITE_SHORT( usDur );
				WRITE_SHORT( usFreq );
			MESSAGE_END();
		}

		return;
	}

	if( !bDiedDrowned )
		DeathSound();

	pev->angles.x = 0;
	pev->angles.z = 0;

	SetThink( &CBasePlayer::PlayerDeathThink );
	pev->nextthink = gpGlobals->time + 0.1f;
}

// Set the activity based on an event or current state
void CBasePlayer::SetAnimation( PLAYER_ANIM playerAnim )
{
	int animDesired;
	float speed;
	char szAnim[64];

	speed = pev->velocity.Length2D();

	if( pev->flags & FL_FROZEN )
	{
		speed = 0;
		playerAnim = PLAYER_IDLE;
	}

	if( g_iTPAnimState[ PendingSwitchSlot( this ) ] != TP_ANIM_NONE &&
	    playerAnim != PLAYER_DIE && playerAnim != PLAYER_JUMP && playerAnim != PLAYER_SUPERJUMP )
		return;

	switch( playerAnim )
	{
	case PLAYER_JUMP:
		m_IdealActivity = ACT_HOP;
		break;
	case PLAYER_SUPERJUMP:
		m_IdealActivity = ACT_LEAP;
		break;
	case PLAYER_DIE:
		m_IdealActivity = ACT_DIESIMPLE;
		m_IdealActivity = GetDeathActivity();
		break;
	case PLAYER_ATTACK1:
		switch( m_Activity )
		{
		case ACT_HOVER:
		case ACT_SWIM:
		case ACT_HOP:
		case ACT_LEAP:
		case ACT_DIESIMPLE:
			m_IdealActivity = m_Activity;
			break;
		default:
			m_IdealActivity = ACT_RANGE_ATTACK1;
			break;
		}
		break;
	case PLAYER_IDLE:
	case PLAYER_WALK:
		if( pev->waterlevel > 1 )
		{
			if( speed == 0 )
				m_IdealActivity = ACT_HOVER;
			else
				m_IdealActivity = ACT_SWIM;
		}
		else if( !FBitSet( pev->flags, FL_ONGROUND ) && ( m_Activity == ACT_HOP || m_Activity == ACT_LEAP ) )	// Still jumping
		{
			m_IdealActivity = m_Activity;
		}
		else
		{
			m_IdealActivity = ACT_WALK;
		}
		break;
	}

	switch( m_IdealActivity )
	{
	case ACT_HOVER:
	case ACT_LEAP:
	case ACT_SWIM:
	case ACT_HOP:
	case ACT_DIESIMPLE:
	default:
		if( m_Activity == m_IdealActivity )
			return;
		m_Activity = m_IdealActivity;

		animDesired = LookupActivity( m_Activity );

		// Already using the desired animation?
		if( pev->sequence == animDesired )
			return;

		pev->gaitsequence = 0;
		pev->sequence = animDesired;
		pev->frame = 0;
		ResetSequenceInfo();
		return;
	case ACT_RANGE_ATTACK1:
		if( FBitSet( pev->flags, FL_DUCKING ) )	// crouching
			strcpy( szAnim, "crouch_shoot_" );
		else
			strcpy( szAnim, "ref_shoot_" );
		strcat( szAnim, m_szAnimExtention );
		animDesired = LookupSequence( szAnim );
		if( animDesired == -1 )
			animDesired = 0;

		if( pev->sequence != animDesired || !m_fSequenceLoops )
		{
			pev->frame = 0;
		}

		if( !m_fSequenceLoops )
		{
			pev->effects |= EF_NOINTERP;
		}

		m_Activity = m_IdealActivity;

		pev->sequence = animDesired;
		ResetSequenceInfo();
		break;
	case ACT_WALK:
		if( m_Activity != ACT_RANGE_ATTACK1 || m_fSequenceFinished )
		{
			if( FBitSet( pev->flags, FL_DUCKING ) )	// crouching
				strcpy( szAnim, "crouch_aim_" );
			else
				strcpy( szAnim, "ref_aim_" );
			strcat( szAnim, m_szAnimExtention );
			animDesired = LookupSequence( szAnim );
			if( animDesired == -1 )
				animDesired = 0;
			m_Activity = ACT_WALK;
		}
		else
		{
			animDesired = pev->sequence;
		}
	}

	if( FBitSet( pev->flags, FL_DUCKING ) )
	{
		if( speed == 0 )
		{
			pev->gaitsequence = LookupActivity( ACT_CROUCHIDLE );
			// pev->gaitsequence = LookupActivity( ACT_CROUCH );
		}
		else
		{
			pev->gaitsequence = LookupActivity( ACT_CROUCH );
		}
	}
	else if( g_bPlayerSprinting[ PendingSwitchSlot( this ) ] && speed > 40.0f )
	{
		int iSeqRun2 = LookupSequence( "run2" );
		pev->gaitsequence = ( iSeqRun2 >= 0 ) ? iSeqRun2 : 3;
	}
	else if( speed > 220 )
	{
		int iSeqRun = LookupSequence( "run" );
		pev->gaitsequence = ( iSeqRun >= 0 ) ? iSeqRun : LookupActivity( ACT_RUN );
	}
	else if( speed > 0 )
	{
		pev->gaitsequence = LookupActivity( ACT_WALK );
	}
	else
	{
		// pev->gaitsequence = LookupActivity( ACT_WALK );
		pev->gaitsequence = LookupSequence( "deep_idle" );
	}

	// Already using the desired animation?
	if( pev->sequence == animDesired )
		return;

	//ALERT( at_console, "Set animation to %d\n", animDesired );
	// Reset to first frame of desired animation
	pev->sequence = animDesired;
	pev->frame = 0;
	ResetSequenceInfo();
}

/*
===========
TabulateAmmo
This function is used to find and store 
all the ammo we have into the ammo vars.
============
*/
void CBasePlayer::TabulateAmmo()
{
	ammo_9mm = AmmoInventory( GetAmmoIndex( "9mm" ) );
	ammo_357 = AmmoInventory( GetAmmoIndex( "357" ) );
	ammo_argrens = AmmoInventory( GetAmmoIndex( "ARgrenades" ) );
	ammo_bolts = AmmoInventory( GetAmmoIndex( "bolts" ) );
	ammo_buckshot = AmmoInventory( GetAmmoIndex( "buckshot" ) );
	ammo_rockets = AmmoInventory( GetAmmoIndex( "rockets" ) );
	ammo_uranium = AmmoInventory( GetAmmoIndex( "uranium" ) );
	ammo_hornets = AmmoInventory( GetAmmoIndex( "Hornets" ) );
}

/*
===========
WaterMove
============
*/
#define AIRTIME	12		// lung full of air lasts this many seconds

void CBasePlayer::WaterMove()
{
	int air;

	if( pev->movetype == MOVETYPE_NOCLIP )
		return;

	if( pev->health < 0 )
		return;

	// waterlevel 0 - not in water
	// waterlevel 1 - feet in water
	// waterlevel 2 - waist in water
	// waterlevel 3 - head in water

	int iWaterSlot = PendingSwitchSlot( this );
	if( pev->waterlevel != 3 ) 
	{
		// Al salir del agua: corta sonic_drown.wav y limpia blur al instante
		StopDrownSequence( this, TRUE );

		// play 'up for air' sound
		if( pev->air_finished < gpGlobals->time )
			EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_wade1.wav", 1, ATTN_NORM );
		else if( pev->air_finished < gpGlobals->time + 9 )
			EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/pl_wade2.wav", 1, ATTN_NORM );

		pev->air_finished = gpGlobals->time + AIRTIME;
		pev->dmg = 2;

		// if we took drowning damage, give it back slowly
		if( m_idrowndmg > m_idrownrestored )
		{
			m_bitsDamageType |= DMG_DROWNRECOVER;
			m_bitsDamageType &= ~DMG_DROWN;
			m_rgbTimeBasedDamage[itbd_DrownRecover] = 0;
		}
	}
	else
	{	// fully under water
		m_bitsDamageType &= ~DMG_DROWNRECOVER;
		m_rgbTimeBasedDamage[itbd_DrownRecover] = 0;

		if( pev->air_finished < gpGlobals->time )		// drown!
		{
			// Inicia sonic_drown.wav (21s) en CHAN_STREAM para no pisar otros sonidos
			if( !g_bDrownSoundPlaying[iWaterSlot] )
			{
				g_bDrownSoundPlaying[iWaterSlot] = TRUE;
				g_flDrownStartTime[iWaterSlot] = gpGlobals->time;
				g_bDrownWarnBlurSent[iWaterSlot] = FALSE;
				g_flDrownNextPain[iWaterSlot] = gpGlobals->time + 0.5f;
				STOP_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/sonic_drown.wav" );
				EMIT_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/sonic_drown.wav", 1.0f, ATTN_NONE );
			}

			float flDrownElapsed = gpGlobals->time - g_flDrownStartTime[iWaterSlot];

			// 18.78s: aviso borroso suave
			if( !g_bDrownWarnBlurSent[iWaterSlot] && flDrownElapsed >= DROWN_BLUR_WARN_TIME )
			{
				g_bDrownWarnBlurSent[iWaterSlot] = TRUE;
				CLIENT_COMMAND( edict(), "cl_hloe_screen_blur 3\n" );
			}

			// 19.60s: inicia secuencia cinematografica de 1.40s hacia muerte por ahogamiento
			if( !g_bDrownAnimActive[iWaterSlot] && flDrownElapsed >= DROWN_ANIM_START_TIME )
			{
				StartDrownDeathAnim( this );
			}

			// Si ya esta en la animacion final de 1.40s, al cumplirse mata con modo ahogado
			if( g_bDrownAnimActive[iWaterSlot] )
			{
				if( gpGlobals->time - g_flDrownAnimStart[iWaterSlot] >= ( DROWN_DEATH_TIME - DROWN_ANIM_START_TIME ) )
				{
					g_bDiedDrowned[iWaterSlot] = TRUE;
					pev->takedamage = DAMAGE_AIM;
					g_flImmortalEndTime[iWaterSlot] = 0.0f;
					g_flShieldEndTime[iWaterSlot] = 0.0f;
					TakeDamage( VARS( eoNullEntity ), VARS( eoNullEntity ), pev->health + 100.0f, DMG_DROWN | DMG_NEVERGIB );
				}
			}
			else if( pev->pain_finished < gpGlobals->time )
			{
				pev->dmg += 1;
				if( pev->dmg > 5 )
					pev->dmg = 5;

				// Si el dano iba a matarlo ya, dispara primero la animacion en 1ra persona
				if( pev->health <= pev->dmg && gpGlobals->time >= g_flImmortalEndTime[iWaterSlot] && gpGlobals->time >= g_flShieldEndTime[iWaterSlot] )
				{
					StartDrownDeathAnim( this );
				}
				else
				{
					TakeDamage( VARS( eoNullEntity ), VARS( eoNullEntity ), pev->dmg, DMG_DROWN );
					m_idrowndmg += (int)pev->dmg;

					// Quejidos de ahogamiento en CHAN_AUTO para no cortar sonic_drown ni otros audios
					if( gpGlobals->time >= g_flDrownNextPain[iWaterSlot] )
					{
						g_flDrownNextPain[iWaterSlot] = gpGlobals->time + 1.8f;
						switch( RANDOM_LONG( 0, 2 ) )
						{
						case 0: EMIT_SOUND( ENT( pev ), CHAN_AUTO, "player/gordon/drown_pain1.wav", 1.0f, ATTN_NONE ); break;
						case 1: EMIT_SOUND( ENT( pev ), CHAN_AUTO, "player/gordon/drown_pain2.wav", 1.0f, ATTN_NONE ); break;
						case 2: EMIT_SOUND( ENT( pev ), CHAN_AUTO, "player/gordon/drown_pain3.wav", 1.0f, ATTN_NONE ); break;
						}
					}
				}

				pev->pain_finished = gpGlobals->time + 1.0f;
			}
		}
		else
		{
			StopDrownSequence( this, TRUE );
			m_bitsDamageType &= ~DMG_DROWN;
		}
	}

	if( !pev->waterlevel )
	{
		if( FBitSet( pev->flags, FL_INWATER ) )
		{
			ClearBits( pev->flags, FL_INWATER );
		}
		return;
	}

	// make bubbles
	if( pev->waterlevel == 3 )
	{
		air = (int)( pev->air_finished - gpGlobals->time );
		if( !RANDOM_LONG( 0, 0x1f ) && RANDOM_LONG( 0, AIRTIME - 1 ) >= air )
		{
			switch( RANDOM_LONG( 0, 3 ) )
			{
				case 0:
					EMIT_SOUND( ENT( pev ), CHAN_BODY, "player/pl_swim1.wav", 0.8, ATTN_NORM );
					break;
				case 1:
					EMIT_SOUND( ENT( pev ), CHAN_BODY, "player/pl_swim2.wav", 0.8, ATTN_NORM );
					break;
				case 2:
					EMIT_SOUND( ENT( pev ), CHAN_BODY, "player/pl_swim3.wav", 0.8, ATTN_NORM );
					break;
				case 3:
					EMIT_SOUND( ENT( pev ), CHAN_BODY, "player/pl_swim4.wav", 0.8, ATTN_NORM );
					break;
			}
		}
	}

	if( pev->watertype == CONTENT_LAVA )		// do damage
	{
		if( pev->dmgtime < gpGlobals->time )
			TakeDamage( VARS( eoNullEntity ), VARS( eoNullEntity ), 10 * pev->waterlevel, DMG_BURN );
	}
	else if( pev->watertype == CONTENT_SLIME )		// do damage
	{
		pev->dmgtime = gpGlobals->time + 1;
		TakeDamage( VARS( eoNullEntity ), VARS( eoNullEntity ), 4 * pev->waterlevel, DMG_ACID );
	}

	if( !FBitSet( pev->flags, FL_INWATER ) )
	{
		SetBits( pev->flags, FL_INWATER );
		pev->dmgtime = 0;
	}
}

// TRUE if the player is attached to a ladder
BOOL CBasePlayer::IsOnLadder( void )
{ 
	return ( pev->movetype == MOVETYPE_FLY );
}

void CBasePlayer::PlayerDeathThink( void )
{
	float flForward;

	if( FBitSet( pev->flags, FL_ONGROUND ) )
	{
		flForward = pev->velocity.Length() - 20;
		if( flForward <= 0 )
			pev->velocity = g_vecZero;
		else    
			pev->velocity = flForward * pev->velocity.Normalize();
	}

	if( HasWeapons() )
	{
		// we drop the guns here because weapons that have an area effect and can kill their user
		// will sometimes crash coming back from CBasePlayer::Killed() if they kill their owner because the
		// player class sometimes is freed. It's safer to manipulate the weapons once we know
		// we aren't calling into any of their code anymore through the player pointer.
		PackDeadPlayerItems();
	}

	if( pev->modelindex && ( !m_fSequenceFinished ) && ( pev->deadflag == DEAD_DYING ))
	{
		StudioFrameAdvance();

		m_flRespawnTimer = gpGlobals->frametime + m_flRespawnTimer;	// Note, these aren't necessarily real "frames", so behavior is dependent on # of client movement commands
		if( m_flRespawnTimer < 4.0f )   // Animations should be no longer than this
			return;
	}

	if( pev->deadflag == DEAD_DYING )
	{
		if( g_pGameRules->IsMultiplayer() && m_fSequenceFinished && pev->movetype == MOVETYPE_NONE )
		{
			CopyToBodyQue( pev );
			pev->modelindex = 0;
		}
		pev->deadflag = DEAD_DEAD;
	}

	// once we're done animating our death and we're on the ground, we want to set movetype to None so our dead body won't do collisions and stuff anymore
	// this prevents a bug where the dead body would go to a player's head if he walked over it while the dead player was clicking their button to respawn
	if( pev->movetype != MOVETYPE_NONE && FBitSet( pev->flags, FL_ONGROUND ) )
		pev->movetype = MOVETYPE_NONE;

	StopAnimation();

	pev->effects |= EF_NOINTERP;
	pev->framerate = 0.0;

	BOOL fAnyButtonDown = ( pev->button & ~IN_SCORE );

	// wait for all buttons released
	if( pev->deadflag == DEAD_DEAD )
	{
		if( fAnyButtonDown )
			return;

		if( g_pGameRules->FPlayerCanRespawn( this ) )
		{
			m_fDeadTime = gpGlobals->time;
			pev->deadflag = DEAD_RESPAWNABLE;
		}

		return;
	}

	// if the player has been dead for one second longer than allowed by forcerespawn,
	// forcerespawn isn't on. Send the player off to an intermission camera until they
	// choose to respawn.
	if( g_pGameRules->IsMultiplayer() && ( gpGlobals->time > ( m_fDeadTime + 6 ) ) && !( m_afPhysicsFlags & PFLAG_OBSERVER ) )
	{
		// go to dead camera. 
		StartDeathCam();
	}

	if( pev->iuser1 )	// player is in spectator mode
		return;

	// wait for any button down,  or mp_forcerespawn is set and the respawn time is up
	if( !fAnyButtonDown && !( g_pGameRules->IsMultiplayer() && forcerespawn.value > 0 && ( gpGlobals->time > ( m_fDeadTime + 5 ) ) ) )
		return;

	pev->button = 0;
	m_flRespawnTimer = 0;

	//ALERT( at_console, "Respawn\n" );

	respawn( pev, !( m_afPhysicsFlags & PFLAG_OBSERVER ) );// don't copy a corpse if we're in deathcam.
	pev->nextthink = -1;
}

//=========================================================
// StartDeathCam - find an intermission spot and send the
// player off into observer mode
//=========================================================
void CBasePlayer::StartDeathCam( void )
{
	edict_t *pSpot, *pNewSpot;
	int iRand;

	if( pev->view_ofs == g_vecZero )
	{
		// don't accept subsequent attempts to StartDeathCam()
		return;
	}

	pSpot = FIND_ENTITY_BY_CLASSNAME( NULL, "info_intermission" );

	if( !FNullEnt( pSpot ) )
	{
		// at least one intermission spot in the world.
		iRand = RANDOM_LONG( 0, 3 );

		while( iRand > 0 )
		{
			pNewSpot = FIND_ENTITY_BY_CLASSNAME( pSpot, "info_intermission" );

			if( pNewSpot )
			{
				pSpot = pNewSpot;
			}

			iRand--;
		}

		CopyToBodyQue( pev );

		UTIL_SetOrigin( pev, pSpot->v.origin );
		pev->angles = pev->v_angle = pSpot->v.v_angle;
	}
	else
	{
		// no intermission spot. Push them up in the air, looking down at their corpse
		TraceResult tr;
		CopyToBodyQue( pev );
		UTIL_TraceLine( pev->origin, pev->origin + Vector( 0, 0, 128 ), ignore_monsters, edict(), &tr );

		UTIL_SetOrigin( pev, tr.vecEndPos );
		pev->angles = pev->v_angle = UTIL_VecToAngles( tr.vecEndPos - pev->origin );
	}

	// start death cam
	m_afPhysicsFlags |= PFLAG_OBSERVER;
	pev->view_ofs = g_vecZero;
	pev->fixangle = TRUE;
	pev->solid = SOLID_NOT;
	pev->takedamage = DAMAGE_NO;
	pev->movetype = MOVETYPE_NONE;
	pev->modelindex = 0;
}

void CBasePlayer::StartObserver( Vector vecPosition, Vector vecViewAngle )
{
	// clear any clientside entities attached to this player
	MESSAGE_BEGIN( MSG_PAS, SVC_TEMPENTITY, pev->origin );
		WRITE_BYTE( TE_KILLPLAYERATTACHMENTS );
		WRITE_BYTE( (BYTE)entindex() );
	MESSAGE_END();

	// Holster weapon immediately, to allow it to cleanup
	if( m_pActiveItem )
		m_pActiveItem->Holster();

	if( m_pTank != 0 )
		m_pTank->Use( this, this, USE_OFF, 0 );

	// clear out the suit message cache so we don't keep chattering
	SetSuitUpdate( NULL, FALSE, 0 );

	// Tell Ammo Hud that the player is dead
	MESSAGE_BEGIN( MSG_ONE, gmsgCurWeapon, NULL, pev );
		WRITE_BYTE( 0 );
		WRITE_BYTE( 0XFF );
		WRITE_BYTE( 0xFF );
	MESSAGE_END();

	// reset FOV
	m_iFOV = m_iClientFOV = 0;
	pev->fov = m_iFOV;
	MESSAGE_BEGIN( MSG_ONE, gmsgSetFOV, NULL, pev );
		WRITE_BYTE( 0 );
	MESSAGE_END();

	// Setup flags
	m_iHideHUD = ( HIDEHUD_HEALTH | HIDEHUD_FLASHLIGHT | HIDEHUD_WEAPONS );
	m_afPhysicsFlags |= PFLAG_OBSERVER;
	pev->effects = EF_NODRAW;
	pev->view_ofs = g_vecZero;
	pev->angles = pev->v_angle = vecViewAngle;
	pev->fixangle = TRUE;
	pev->solid = SOLID_NOT;
	pev->takedamage = DAMAGE_NO;
	pev->movetype = MOVETYPE_NONE;
	ClearBits( m_afPhysicsFlags, PFLAG_DUCKING );
	ClearBits( pev->flags, FL_DUCKING );
	pev->deadflag = DEAD_RESPAWNABLE;
	pev->health = 1;

	// Clear out the status bar
	m_fInitHUD = TRUE;

	m_szTeamName[0] = '\0';
	MESSAGE_BEGIN( MSG_ALL, gmsgTeamInfo );
		WRITE_BYTE( ENTINDEX(edict()) );
		WRITE_STRING( "" );
	MESSAGE_END();

	// Remove all the player's stuff
	RemoveAllItems( FALSE );

	// Move them to the new position
	UTIL_SetOrigin( pev, vecPosition );

	// Find a player to watch
	m_flNextObserverInput = 0;
	Observer_SetMode( m_iObserverLastMode );
}

//
// PlayerUse - handles USE keypress
//
#define	PLAYER_SEARCH_RADIUS	(float)64

void CBasePlayer::PlayerUse( void )
{
	if( IsObserver() )
		return;

	// Was use pressed or released?
	if( !( ( pev->button | m_afButtonPressed | m_afButtonReleased) & IN_USE ) )
		return;

	// Hit Use on a train?
	if( m_afButtonPressed & IN_USE )
	{
		if( m_pTank != 0 )
		{
			// Stop controlling the tank
			// TODO: Send HUD Update
			m_pTank->Use( this, this, USE_OFF, 0 );
			return;
		}
		else
		{
			if( m_afPhysicsFlags & PFLAG_ONTRAIN )
			{
				m_afPhysicsFlags &= ~PFLAG_ONTRAIN;
				m_iTrain = TRAIN_NEW|TRAIN_OFF;

				CBaseEntity *pTrain = Instance( pev->groundentity );
				if( pTrain && pTrain->Classify() == CLASS_VEHICLE )
				{
					( (CFuncVehicle *)pTrain )->m_pDriver = NULL;
				}
				return;
			}
			else
			{	// Start controlling the train!
				CBaseEntity *pTrain = CBaseEntity::Instance( pev->groundentity );

				if( pTrain && !( pev->button & IN_JUMP ) && FBitSet( pev->flags, FL_ONGROUND ) && ( pTrain->ObjectCaps() & FCAP_DIRECTIONAL_USE ) && pTrain->OnControls( pev ) )
				{
					m_afPhysicsFlags |= PFLAG_ONTRAIN;
					m_iTrain = TrainSpeed( (int)pTrain->pev->speed, pTrain->pev->impulse );
					m_iTrain |= TRAIN_NEW;

					if( pTrain->Classify() == CLASS_VEHICLE )
					{
						EMIT_SOUND( ENT( pev ), CHAN_ITEM, "plats/vehicle_ignition.wav", 0.8, ATTN_NORM );
						( (CFuncVehicle *)pTrain )->m_pDriver = this;
					}
					else
						EMIT_SOUND( ENT( pev ), CHAN_ITEM, "plats/train_use1.wav", 0.8, ATTN_NORM );
					return;
				}
			}
		}
	}

	CBaseEntity *pObject = NULL;
	CBaseEntity *pClosest = NULL;
	Vector vecLOS;
	float flMaxDot = VIEW_FIELD_NARROW;
	float flDot;

	UTIL_MakeVectors( pev->v_angle );// so we know which way we are facing

	while( ( pObject = UTIL_FindEntityInSphere( pObject, pev->origin, PLAYER_SEARCH_RADIUS ) ) != NULL )
	{
		if( pObject->ObjectCaps() & ( FCAP_IMPULSE_USE | FCAP_CONTINUOUS_USE | FCAP_ONOFF_USE ) )
		{
			// !!!PERFORMANCE- should this check be done on a per case basis AFTER we've determined that
			// this object is actually usable? This dot is being done for every object within PLAYER_SEARCH_RADIUS
			// when player hits the use key. How many objects can be in that area, anyway? (sjb)
			vecLOS = ( VecBModelOrigin( pObject->pev ) - ( pev->origin + pev->view_ofs ) );

			// This essentially moves the origin of the target to the corner nearest the player to test to see 
			// if it's "hull" is in the view cone
			vecLOS = UTIL_ClampVectorToBox( vecLOS, pObject->pev->size * 0.5 );

			flDot = DotProduct( vecLOS , gpGlobals->v_forward );
			if( flDot > flMaxDot )
			{
				// only if the item is in front of the user
				pClosest = pObject;
				flMaxDot = flDot;
				//ALERT( at_console, "%s : %f\n", STRING( pObject->pev->classname ), flDot );
			}
			//ALERT( at_console, "%s : %f\n", STRING( pObject->pev->classname ), flDot );
		}
	}
	pObject = pClosest;

	// Found an object
	if( pObject )
	{
		//!!!UNDONE: traceline here to prevent USEing buttons through walls			
		int caps = pObject->ObjectCaps();

		if( m_afButtonPressed & IN_USE )
			EMIT_SOUND( ENT(pev), CHAN_ITEM, "common/wpn_select.wav", 0.4, ATTN_NORM );

		if( ( ( pev->button & IN_USE ) && ( caps & FCAP_CONTINUOUS_USE ) ) ||
			 ( ( m_afButtonPressed & IN_USE ) && ( caps & ( FCAP_IMPULSE_USE | FCAP_ONOFF_USE ) ) ) )
		{
			if( caps & FCAP_CONTINUOUS_USE )
				m_afPhysicsFlags |= PFLAG_USING;

			pObject->Use( this, this, USE_SET, 1 );
		}
		// UNDONE: Send different USE codes for ON/OFF.  Cache last ONOFF_USE object to send 'off' if you turn away
		else if( ( m_afButtonReleased & IN_USE ) && ( pObject->ObjectCaps() & FCAP_ONOFF_USE ) )	// BUGBUG This is an "off" use
		{
			pObject->Use( this, this, USE_SET, 0 );
		}
	}
	else
	{
		if( m_afButtonPressed & IN_USE )
			EMIT_SOUND( ENT( pev ), CHAN_ITEM, "common/wpn_denyselect.wav", 0.4, ATTN_NORM );
	}
}

static BOOL g_bDoubleJumpUsed[33];

void CBasePlayer::Jump()
{
	Vector vecWallCheckDir;// direction we're tracing a line to find a wall when walljumping
	Vector vecAdjustedVelocity;
	Vector vecSpot;
	TraceResult tr;

	if( FBitSet( pev->flags, FL_WATERJUMP ) )
		return;

	if( pev->waterlevel >= 2 )
	{
		return;
	}

	// jump velocity is sqrt( height * gravity * 2)

	// If this isn't the first frame pressing the jump button, break out.
	if( !FBitSet( m_afButtonPressed, IN_JUMP ) )
		return;         // don't pogo stick

	if( !( pev->flags & FL_ONGROUND ) || !pev->groundentity )
	{
		int iDJSlot = PendingSwitchSlot( this );
		if( !g_bDoubleJumpUsed[iDJSlot] && IsAlive() && pev->movetype != MOVETYPE_FLY &&
			FBitSet( pev->weapons, (1 << WEAPON_SUIT) ) && pev->armorvalue >= 1.0f )
		{
			g_bDoubleJumpUsed[iDJSlot] = TRUE;
			pev->armorvalue = Q_max( 0.0f, pev->armorvalue - 1.0f );
			pev->velocity.z = 270.0f;
			SetAnimation( PLAYER_JUMP );
			EMIT_SOUND( ENT( pev ), CHAN_AUTO, "player/gordon/doublejump.wav", 1.0f, ATTN_NORM );
		}
		return;
	}

	// many features in this function use v_forward, so makevectors now.
	UTIL_MakeVectors( pev->angles );

	// ClearBits( pev->flags, FL_ONGROUND );		// don't stairwalk

	BOOL bIsLongJump = FALSE;
	if( m_fLongJump &&
		( pev->button & IN_DUCK ) &&
		( pev->flDuckTime > 0 ) &&
		pev->velocity.Length() > 50 )
	{
		bIsLongJump = TRUE;
		SetAnimation( PLAYER_SUPERJUMP );
	}
	else
	{
		SetAnimation( PLAYER_JUMP );
	}
	Player_OnJumpStart( this, bIsLongJump );

	// If you're standing on a conveyor, add it's velocity to yours (for momentum)
	entvars_t *pevGround = VARS( pev->groundentity );
	if( pevGround )
	{
		if( pevGround->flags & FL_CONVEYOR )
		{
			pev->velocity = pev->velocity + pev->basevelocity;
		}

		if( FClassnameIs( pevGround, "func_vehicle" ))
		{
			pev->velocity = pevGround->velocity + pev->velocity;
		}
	}
}

// This is a glorious hack to find free space when you've crouched into some solid space
// Our crouching collisions do not work correctly for some reason and this is easier
// than fixing the problem :(
void FixPlayerCrouchStuck( edict_t *pPlayer )
{
	TraceResult trace;

	// Move up as many as 18 pixels if the player is stuck.
	for( int i = 0; i < 18; i++ )
	{
		UTIL_TraceHull( pPlayer->v.origin, pPlayer->v.origin, dont_ignore_monsters, head_hull, pPlayer, &trace );
		if( trace.fStartSolid )
			pPlayer->v.origin.z++;
		else
			break;
	}
}

void CBasePlayer::Duck()
{
	if( pev->button & IN_DUCK )
	{
		if( m_IdealActivity != ACT_LEAP )
		{
			SetAnimation( PLAYER_WALK );
		}
	}
}

//
// ID's player as such.
//
int CBasePlayer::Classify( void )
{
	return CLASS_PLAYER;
}

void CBasePlayer::AddPoints( int score, BOOL bAllowNegativeScore )
{
	// Positive score always adds
	if( score < 0 )
	{
		if( !bAllowNegativeScore )
		{
			if( pev->frags < 0 )		// Can't go more negative
				return;

			if( -score > pev->frags )	// Will this go negative?
			{
				score = (int)( -pev->frags );		// Sum will be 0
			}
		}
	}

	pev->frags += score;

	MESSAGE_BEGIN( MSG_ALL, gmsgScoreInfo );
		WRITE_BYTE( ENTINDEX( edict() ) );
		WRITE_SHORT( (int)pev->frags );
		WRITE_SHORT( m_iDeaths );
		WRITE_SHORT( 0 );
		WRITE_SHORT( g_pGameRules->GetTeamIndex( m_szTeamName ) + 1 );
	MESSAGE_END();
}

void CBasePlayer::AddPointsToTeam( int score, BOOL bAllowNegativeScore )
{
	int index = entindex();

	for( int i = 1; i <= gpGlobals->maxClients; i++ )
	{
		CBaseEntity *pPlayer = UTIL_PlayerByIndex( i );

		if( pPlayer && i != index )
		{
			if( g_pGameRules->PlayerRelationship( this, pPlayer ) == GR_TEAMMATE )
			{
				pPlayer->AddPoints( score, bAllowNegativeScore );
			}
		}
	}
}

//Player ID
void CBasePlayer::InitStatusBar()
{
	m_flStatusBarDisappearDelay = 0;
	m_SbarString1[0] = m_SbarString0[0] = 0; 
}

void CBasePlayer::UpdateStatusBar()
{
	int newSBarState[SBAR_END] = {0};
	char sbuf0[SBAR_STRING_SIZE];
	char sbuf1[ SBAR_STRING_SIZE ];

	strcpy( sbuf0, m_SbarString0 );
	strcpy( sbuf1, m_SbarString1 );

	// Find an ID Target
	TraceResult tr;
	UTIL_MakeVectors( pev->v_angle + pev->punchangle );
	Vector vecSrc = EyePosition();
	Vector vecEnd = vecSrc + ( gpGlobals->v_forward * MAX_ID_RANGE );
	UTIL_TraceLine( vecSrc, vecEnd, dont_ignore_monsters, edict(), &tr );

	if( tr.flFraction != 1.0f )
	{
		if( !FNullEnt( tr.pHit ) )
		{
			CBaseEntity *pEntity = CBaseEntity::Instance( tr.pHit );

			if( pEntity->Classify() == CLASS_PLAYER )
			{
				newSBarState[SBAR_ID_TARGETNAME] = ENTINDEX( pEntity->edict() );
				strcpy( sbuf1, "1 %p1\n2 Health: %i2%%\n3 Armor: %i3%%" );

				// allies and medics get to see the targets health
				if( g_pGameRules->PlayerRelationship( this, pEntity ) == GR_TEAMMATE )
				{
					newSBarState[SBAR_ID_TARGETHEALTH] = (int)( 100 * ( pEntity->pev->health / pEntity->pev->max_health ) );
					newSBarState[SBAR_ID_TARGETARMOR] = (int)pEntity->pev->armorvalue; //No need to get it % based since 100 it's the max.
				}

				m_flStatusBarDisappearDelay = gpGlobals->time + 1.0f;
			}
		}
		else if( m_flStatusBarDisappearDelay > gpGlobals->time )
		{
			// hold the values for a short amount of time after viewing the object
			newSBarState[SBAR_ID_TARGETNAME] = m_izSBarState[SBAR_ID_TARGETNAME];
			newSBarState[SBAR_ID_TARGETHEALTH] = m_izSBarState[SBAR_ID_TARGETHEALTH];
			newSBarState[SBAR_ID_TARGETARMOR] = m_izSBarState[SBAR_ID_TARGETARMOR];
		}
	}

	BOOL bForceResend = FALSE;

	if( strcmp( sbuf0, m_SbarString0 ) )
	{
		MESSAGE_BEGIN( MSG_ONE, gmsgStatusText, NULL, pev );
			WRITE_BYTE( 0 );
			WRITE_STRING( sbuf0 );
		MESSAGE_END();

		strcpy( m_SbarString0, sbuf0 );

		// make sure everything's resent
		bForceResend = TRUE;
	}

	if( strcmp( sbuf1, m_SbarString1 ) )
	{
		MESSAGE_BEGIN( MSG_ONE, gmsgStatusText, NULL, pev );
			WRITE_BYTE( 1 );
			WRITE_STRING( sbuf1 );
		MESSAGE_END();

		strcpy( m_SbarString1, sbuf1 );

		// make sure everything's resent
		bForceResend = TRUE;
	}

	// Check values and send if they don't match
	for( int i = 1; i < SBAR_END; i++ )
	{
		if( newSBarState[i] != m_izSBarState[i] || bForceResend )
		{
			MESSAGE_BEGIN( MSG_ONE, gmsgStatusValue, NULL, pev );
				WRITE_BYTE( i );
				WRITE_SHORT( newSBarState[i] );
			MESSAGE_END();

			m_izSBarState[i] = newSBarState[i];
		}
	}
}

#define CLIMB_SHAKE_FREQUENCY		22	// how many frames in between screen shakes when climbing
#define	MAX_CLIMB_SPEED			200	// fastest vertical climbing speed possible
#define	CLIMB_SPEED_DEC			15	// climbing deceleration rate
#define	CLIMB_PUNCH_X			-7  // how far to 'punch' client X axis when climbing
#define CLIMB_PUNCH_Z			7	// how far to 'punch' client Z axis when climbing

void CBasePlayer::PreThink( void )
{
	int buttonsChanged = ( m_afButtonLast ^ pev->button );	// These buttons have changed this frame

	// Debounced button codes for pressed/released
	// UNDONE: Do we need auto-repeat?
	m_afButtonPressed =  buttonsChanged & pev->button;		// The changed ones still down are "pressed"
	m_afButtonReleased = buttonsChanged & ( ~pev->button );	// The ones not down are "released"

	g_pGameRules->PlayerThink( this );

	if( g_fGameOver )
		return;         // intermission or finale

	UTIL_MakeVectors( pev->v_angle );             // is this still used?

	ItemPreFrame();
	WaterMove();

	if( g_pGameRules && g_pGameRules->FAllowFlashlight() )
		m_iHideHUD &= ~HIDEHUD_FLASHLIGHT;
	else
		m_iHideHUD |= HIDEHUD_FLASHLIGHT;

	// JOHN: checks if new client data (for HUD and view control) needs to be sent to the client
	UpdateClientData();

	CheckTimeBasedDamage();

	CheckSuitUpdate();

	// Observer Button Handling
	if( IsObserver() )
	{
		Observer_HandleButtons();
		Observer_CheckTarget();
		Observer_CheckProperties();
		pev->impulse = 0;
		return;
	}

	if( pev->deadflag >= DEAD_DYING )
	{
		PlayerDeathThink();
		return;
	}
	UpdateSprintAndRegen( this );
	Player_UpdateUnderwaterWeapons( this );
	Player_UpdateSlide( this );
	Player_UpdateDance( this );

	// So the correct flags get sent to client asap.
	//
	if( m_afPhysicsFlags & PFLAG_ONTRAIN )
		pev->flags |= FL_ONTRAIN;
	else 
		pev->flags &= ~FL_ONTRAIN;

	// Train speed control
	if( m_afPhysicsFlags & PFLAG_ONTRAIN )
	{
		CBaseEntity *pTrain = CBaseEntity::Instance( pev->groundentity );
		float vel;
		int iGearId;	// Vit_amiN: keeps the train control HUD in sync

		if( !pTrain )
		{
			TraceResult trainTrace;
			// Maybe this is on the other side of a level transition
			UTIL_TraceLine( pev->origin, pev->origin + Vector( 0, 0, -38 ), ignore_monsters, ENT( pev ), &trainTrace );

			// HACKHACK - Just look for the func_tracktrain classname
			if( trainTrace.flFraction != 1.0f && trainTrace.pHit )
			pTrain = CBaseEntity::Instance( trainTrace.pHit );

			if( !pTrain || !( pTrain->ObjectCaps() & FCAP_DIRECTIONAL_USE ) || !pTrain->OnControls( pev ) )
			{
				//ALERT( at_error, "In train mode with no train!\n" );
				m_afPhysicsFlags &= ~PFLAG_ONTRAIN;
				m_iTrain = TRAIN_NEW|TRAIN_OFF;
				if( pTrain )
					( (CFuncVehicle *)pTrain )->m_pDriver = NULL;
				return;
			}
		}
		else if( !FBitSet( pev->flags, FL_ONGROUND ) || FBitSet( pTrain->pev->spawnflags, SF_TRACKTRAIN_NOCONTROL )
			|| ( ( pev->button & ( IN_MOVELEFT | IN_MOVERIGHT )) && pTrain->Classify() != CLASS_VEHICLE ))
		{
			// Turn off the train if you jump, strafe, or the train controls go dead
			m_afPhysicsFlags &= ~PFLAG_ONTRAIN;
			m_iTrain = TRAIN_NEW | TRAIN_OFF;
			( (CFuncVehicle *)pTrain )->m_pDriver = NULL;
			return;
		}

		pev->velocity = g_vecZero;
		vel = 0;

		if( pTrain->Classify() == CLASS_VEHICLE )
		{
			if( pev->button & IN_FORWARD )
			{
				vel = 1;
				pTrain->Use( this, this, USE_SET, vel );
			}

			if( pev->button & IN_BACK )
			{
				vel = -1;
				pTrain->Use( this, this, USE_SET, vel );
			}

			if( pev->button & IN_MOVELEFT )
			{
				vel = 20;
				pTrain->Use( this, this, USE_SET, vel );
			}
			if( pev->button & IN_MOVERIGHT )
			{
				vel = 30;
				pTrain->Use( this, this, USE_SET, vel );
			}
		}
		else
		{
			if( m_afButtonPressed & IN_FORWARD )
			{
				vel = 1;
				pTrain->Use( this, this, USE_SET, vel );
			}
			else if( m_afButtonPressed & IN_BACK )
			{
				vel = -1;
				pTrain->Use( this, this, USE_SET, vel );
			}
		}
		iGearId = TrainSpeed( pTrain->pev->speed, pTrain->pev->impulse );

		if( iGearId != ( m_iTrain & 0x0F ) )	// Vit_amiN: speed changed
		{
			m_iTrain = iGearId;
			m_iTrain |= TRAIN_ACTIVE | TRAIN_NEW;
		}
	}
	else if( m_iTrain & TRAIN_ACTIVE )
		m_iTrain = TRAIN_NEW; // turn off train

	if( pev->button & IN_JUMP )
	{
		// If on a ladder, jump off the ladder
		// else Jump
		Jump();
	}

	// If trying to duck, already ducked, or in the process of ducking
	if( ( pev->button & IN_DUCK ) || FBitSet( pev->flags,FL_DUCKING ) || ( m_afPhysicsFlags & PFLAG_DUCKING ) )
		Duck();

	if( !FBitSet( pev->flags, FL_ONGROUND ) )
	{
		m_flFallVelocity = -pev->velocity.z;
	}

	// StudioFrameAdvance();//!!!HACKHACK!!! Can't be hit by traceline when not animating?

	// Clear out ladder pointer
	m_hEnemy = NULL;

	if( m_afPhysicsFlags & PFLAG_ONBARNACLE )
	{
		pev->velocity = g_vecZero;
	}
}
/* Time based Damage works as follows: 
	1) There are several types of timebased damage:

		#define DMG_PARALYZE		(1 << 14)	// slows affected creature down
		#define DMG_NERVEGAS		(1 << 15)	// nerve toxins, very bad
		#define DMG_POISON		(1 << 16)	// blood poisioning
		#define DMG_RADIATION		(1 << 17)	// radiation exposure
		#define DMG_DROWNRECOVER	(1 << 18)	// drown recovery
		#define DMG_ACID		(1 << 19)	// toxic chemicals or acid burns
		#define DMG_SLOWBURN		(1 << 20)	// in an oven
		#define DMG_SLOWFREEZE		(1 << 21)	// in a subzero freezer

	2) A new hit inflicting tbd restarts the tbd counter - each monster has an 8bit counter,
		per damage type. The counter is decremented every second, so the maximum time 
		an effect will last is 255/60 = 4.25 minutes.  Of course, staying within the radius
		of a damaging effect like fire, nervegas, radiation will continually reset the counter to max.

	3) Every second that a tbd counter is running, the player takes damage.  The damage
		is determined by the type of tdb.  
			Paralyze		- 1/2 movement rate, 30 second duration.
			Nervegas		- 5 points per second, 16 second duration = 80 points max dose.
			Poison			- 2 points per second, 25 second duration = 50 points max dose.
			Radiation		- 1 point per second, 50 second duration = 50 points max dose.
			Drown			- 5 points per second, 2 second duration.
			Acid/Chemical	- 5 points per second, 10 second duration = 50 points max.
			Burn			- 10 points per second, 2 second duration.
			Freeze			- 3 points per second, 10 second duration = 30 points max.

	4) Certain actions or countermeasures counteract the damaging effects of tbds:

		Armor/Heater/Cooler - Chemical(acid),burn, freeze all do damage to armor power, then to body
							- recharged by suit recharger
		Air In Lungs		- drowning damage is done to air in lungs first, then to body
							- recharged by poking head out of water
							- 10 seconds if swiming fast
		Air In SCUBA		- drowning damage is done to air in tanks first, then to body
							- 2 minutes in tanks. Need new tank once empty.
		Radiation Syringe	- Each syringe full provides protection vs one radiation dosage
		Antitoxin Syringe	- Each syringe full provides protection vs one poisoning (nervegas or poison).
		Health kit			- Immediate stop to acid/chemical, fire or freeze damage.
		Radiation Shower	- Immediate stop to radiation damage, acid/chemical or fire damage.
*/

// If player is taking time based damage, continue doing damage to player -
// this simulates the effect of being poisoned, gassed, dosed with radiation etc -
// anything that continues to do damage even after the initial contact stops.
// Update all time based damage counters, and shut off any that are done.

// The m_bitsDamageType bit MUST be set if any damage is to be taken.
// This routine will detect the initial on value of the m_bitsDamageType
// and init the appropriate counter.  Only processes damage every second.

//#define PARALYZE_DURATION		30		// number of 2 second intervals to take damage
//#define PARALYZE_DAMAGE		0.0		// damage to take each 2 second interval

//#define NERVEGAS_DURATION		16
//#define NERVEGAS_DAMAGE		5.0

//#define POISON_DURATION		25
//#define POISON_DAMAGE			2.0

//#define RADIATION_DURATION		50
//#define RADIATION_DAMAGE		1.0

//#define ACID_DURATION			10
//#define ACID_DAMAGE			5.0

//#define SLOWBURN_DURATION		2
//#define SLOWBURN_DAMAGE		1.0

//#define SLOWFREEZE_DURATION		1.0
//#define SLOWFREEZE_DAMAGE		3.0

void CBasePlayer::CheckTimeBasedDamage() 
{
	int i;
	BYTE bDuration = 0;

	//static float gtbdPrev = 0.0;

	if( !( m_bitsDamageType & DMG_TIMEBASED ) )
		return;

	// only check for time based damage approx. every 2 seconds
	if( fabs( gpGlobals->time - m_tbdPrev ) < 2.0f )
		return;

	m_tbdPrev = gpGlobals->time;

	for( i = 0; i < CDMG_TIMEBASED; i++ )
	{
		// make sure bit is set for damage type
		if( m_bitsDamageType & ( DMG_PARALYZE << i ) )
		{
			switch( i )
			{
			case itbd_Paralyze:
				// UNDONE - flag movement as half-speed
				bDuration = PARALYZE_DURATION;
				break;
			case itbd_NerveGas:
				//TakeDamage( pev, pev, NERVEGAS_DAMAGE, DMG_GENERIC );
				bDuration = NERVEGAS_DURATION;
				break;
			case itbd_Poison:
				TakeDamage( pev, pev, POISON_DAMAGE, DMG_GENERIC );
				bDuration = POISON_DURATION;
				break;
			case itbd_Radiation:
				//TakeDamage( pev, pev, RADIATION_DAMAGE, DMG_GENERIC );
				bDuration = RADIATION_DURATION;
				break;
			case itbd_DrownRecover:
				// NOTE: this hack is actually used to RESTORE health
				// after the player has been drowning and finally takes a breath
				if( m_idrowndmg > m_idrownrestored )
				{
					int idif = Q_min( m_idrowndmg - m_idrownrestored, 10 );

					TakeHealth( idif, DMG_GENERIC );
					m_idrownrestored += idif;
				}
				bDuration = 4;	// get up to 5*10 = 50 points back
				break;
			case itbd_Acid:
				//TakeDamage( pev, pev, ACID_DAMAGE, DMG_GENERIC );
				bDuration = ACID_DURATION;
				break;
			case itbd_SlowBurn:
				//TakeDamage( pev, pev, SLOWBURN_DAMAGE, DMG_GENERIC );
				bDuration = SLOWBURN_DURATION;
				break;
			case itbd_SlowFreeze:
				//TakeDamage( pev, pev, SLOWFREEZE_DAMAGE, DMG_GENERIC );
				bDuration = SLOWFREEZE_DURATION;
				break;
			default:
				bDuration = 0;
			}

			if( m_rgbTimeBasedDamage[i] )
			{
				// use up an antitoxin on poison or nervegas after a few seconds of damage					
				if( ( ( i == itbd_NerveGas ) && ( m_rgbTimeBasedDamage[i] < NERVEGAS_DURATION ) ) ||
					( ( i == itbd_Poison ) && ( m_rgbTimeBasedDamage[i] < POISON_DURATION ) ) )
				{
					if( m_rgItems[ITEM_ANTIDOTE] )
					{
						m_rgbTimeBasedDamage[i] = 0;
						m_rgItems[ITEM_ANTIDOTE]--;
						SetSuitUpdate( "!HEV_HEAL4", FALSE, SUIT_REPEAT_OK );
					}
				}

				// decrement damage duration, detect when done.
				if( !m_rgbTimeBasedDamage[i] || --m_rgbTimeBasedDamage[i] == 0 )
				{
					m_rgbTimeBasedDamage[i] = 0;

					// if we're done, clear damage bits
					m_bitsDamageType &= ~( DMG_PARALYZE << i );	
				}
			}
			else
				// first time taking this damage type - init damage duration
				m_rgbTimeBasedDamage[i] = bDuration;
		}
	}
}

/*
THE POWER SUIT

The Suit provides 3 main functions: Protection, Notification and Augmentation. 
Some functions are automatic, some require power. 
The player gets the suit shortly after getting off the train in C1A0 and it stays
with him for the entire game.

Protection

	Heat/Cold
		When the player enters a hot/cold area, the heating/cooling indicator on the suit 
		will come on and the battery will drain while the player stays in the area. 
		After the battery is dead, the player starts to take damage. 
		This feature is built into the suit and is automatically engaged.
	Radiation Syringe
		This will cause the player to be immune from the effects of radiation for N seconds. Single use item.
	Anti-Toxin Syringe
		This will cure the player from being poisoned. Single use item.
	Health
		Small (1st aid kits, food, etc.)
		Large (boxes on walls)
	Armor
		The armor works using energy to create a protective field that deflects a
		percentage of damage projectile and explosive attacks. After the armor has been deployed,
		it will attempt to recharge itself to full capacity with the energy reserves from the battery.
		It takes the armor N seconds to fully charge. 

Notification (via the HUD)

x	Health
x	Ammo  
x	Automatic Health Care
		Notifies the player when automatic healing has been engaged. 
x	Geiger counter
		Classic Geiger counter sound and status bar at top of HUD 
		alerts player to dangerous levels of radiation. This is not visible when radiation levels are normal.
x	Poison
	Armor
		Displays the current level of armor. 

Augmentation 

	Reanimation (w/adrenaline)
		Causes the player to come back to life after he has been dead for 3 seconds. 
		Will not work if player was gibbed. Single use.
	Long Jump
		Used by hitting the ??? key(s). Caused the player to further than normal.
	SCUBA	
		Used automatically after picked up and after player enters the water. 
		Works for N seconds. Single use.	
	
Things powered by the battery

	Armor		
		Uses N watts for every M units of damage.
	Heat/Cool	
		Uses N watts for every second in hot/cold area.
	Long Jump	
		Uses N watts for every jump.
	Alien Cloak	
		Uses N watts for each use. Each use lasts M seconds.
	Alien Shield	
		Augments armor. Reduces Armor drain by one half
*/

// if in range of radiation source, ping geiger counter

#define GEIGERDELAY 0.25f

void CBasePlayer::UpdateGeigerCounter( void )
{
	BYTE range;

	// delay per update ie: don't flood net with these msgs
	if( gpGlobals->time < m_flgeigerDelay )
		return;

	m_flgeigerDelay = gpGlobals->time + GEIGERDELAY;

	// send range to radition source to client
	range = (BYTE)( m_flgeigerRange / 4 );

	if( range != m_igeigerRangePrev )
	{
		m_igeigerRangePrev = range;

		MESSAGE_BEGIN( MSG_ONE, gmsgGeigerRange, NULL, pev );
			WRITE_BYTE( range );
		MESSAGE_END();
	}

	// reset counter and semaphore
	if( !RANDOM_LONG( 0, 3 ) )
		m_flgeigerRange = 1000;
}

/*
================
CheckSuitUpdate

Play suit update if it's time
================
*/

#define SUITUPDATETIME		3.5f
#define SUITFIRSTUPDATETIME	0.1f

void CBasePlayer::CheckSuitUpdate()
{
	int i;
	int isentence = 0;
	int isearch = m_iSuitPlayNext;

	// Ignore suit updates if no suit
	if( !( pev->weapons & ( 1 << WEAPON_SUIT ) ) )
		return;

	// if in range of radiation source, ping geiger counter
	UpdateGeigerCounter();

	if( g_pGameRules->IsMultiplayer() )
	{
		// don't bother updating HEV voice in multiplayer.
		return;
	}

	if( gpGlobals->time >= m_flSuitUpdate && m_flSuitUpdate > 0 )
	{
		// play a sentence off of the end of the queue
		for( i = 0; i < CSUITPLAYLIST; i++ )
		{
			if( ( isentence = m_rgSuitPlayList[isearch] ) )
				break;

			if( ++isearch == CSUITPLAYLIST )
				isearch = 0;
		}

		if( isentence )
		{
			m_rgSuitPlayList[isearch] = 0;
			if( isentence > 0 )
			{
				// play sentence number
				char sentence[CBSENTENCENAME_MAX + 1];
				strcpy( sentence, "!" );
				strcat( sentence, gszallsentencenames[isentence] );
				EMIT_SOUND_SUIT( ENT( pev ), sentence );
			}
			else
			{
				// play sentence group
				EMIT_GROUPID_SUIT( ENT( pev ), -isentence );
			}
			m_flSuitUpdate = gpGlobals->time + SUITUPDATETIME;
		}
		else
			// queue is empty, don't check 
			m_flSuitUpdate = 0;
	}
}

// add sentence to suit playlist queue. if fgroup is true, then
// name is a sentence group (HEV_AA), otherwise name is a specific
// sentence name ie: !HEV_AA0.  If iNoRepeat is specified in
// seconds, then we won't repeat playback of this word or sentence
// for at least that number of seconds.

void CBasePlayer::SetSuitUpdate( const char *name, int fgroup, int iNoRepeatTime )
{
	int i;
	int isentence;
	int iempty = -1;

	// Ignore suit updates if no suit
	if( !( pev->weapons & ( 1 << WEAPON_SUIT ) ) )
		return;

	if( g_pGameRules->IsMultiplayer() )
	{
		// due to static channel design, etc. We don't play HEV sounds in multiplayer right now.
		return;
	}

	// if name == NULL, then clear out the queue
	if( !name )
	{
		for( i = 0; i < CSUITPLAYLIST; i++ )
			m_rgSuitPlayList[i] = 0;
		return;
	}

	// get sentence or group number
	if( !fgroup )
	{
		isentence = SENTENCEG_Lookup( name, NULL );
		if( isentence < 0 )
			return;
	}
	else
		// mark group number as negative
		isentence = -SENTENCEG_GetIndex( name );

	// check norepeat list - this list lets us cancel
	// the playback of words or sentences that have already
	// been played within a certain time.
	for( i = 0; i < CSUITNOREPEAT; i++ )
	{
		if( isentence == m_rgiSuitNoRepeat[i] )
		{
			// this sentence or group is already in 
			// the norepeat list
			if( m_rgflSuitNoRepeatTime[i] < gpGlobals->time )
			{
				// norepeat time has expired, clear it out
				m_rgiSuitNoRepeat[i] = 0;
				m_rgflSuitNoRepeatTime[i] = 0.0;
				iempty = i;
				break;
			}
			else
			{
				// don't play, still marked as norepeat
				return;
			}
		}
		// keep track of empty slot
		if( !m_rgiSuitNoRepeat[i] )
			iempty = i;
	}

	// sentence is not in norepeat list, save if norepeat time was given
	if( iNoRepeatTime )
	{
		if( iempty < 0 )
			iempty = RANDOM_LONG( 0, CSUITNOREPEAT - 1 ); // pick random slot to take over
		m_rgiSuitNoRepeat[iempty] = isentence;
		m_rgflSuitNoRepeatTime[iempty] = iNoRepeatTime + gpGlobals->time;
	}

	// find empty spot in queue, or overwrite last spot
	m_rgSuitPlayList[m_iSuitPlayNext++] = isentence;
	if( m_iSuitPlayNext == CSUITPLAYLIST )
		m_iSuitPlayNext = 0;

	if( m_flSuitUpdate <= gpGlobals->time )
	{
		if( m_flSuitUpdate == 0 )
			// play queue is empty, don't delay too long before playback
			m_flSuitUpdate = gpGlobals->time + SUITFIRSTUPDATETIME;
		else 
			m_flSuitUpdate = gpGlobals->time + SUITUPDATETIME; 
	}
}

/*
================
CheckPowerups

Check for turning off powerups

GLOBALS ASSUMED SET:  g_ulModelIndexPlayer
================
*/
static void CheckPowerups( entvars_t *pev )
{
	if( pev->health <= 0 )
		return;

	pev->modelindex = g_ulModelIndexPlayer;    // don't use eyes
}

//=========================================================
// UpdatePlayerSound - updates the position of the player's
// reserved sound slot in the sound list.
//=========================================================
void CBasePlayer::UpdatePlayerSound( void )
{
	int iBodyVolume;
	int iVolume;
	CSound *pSound;

	pSound = CSoundEnt::SoundPointerForIndex( CSoundEnt::ClientSoundIndex( edict() ) );

	if( !pSound )
	{
		ALERT( at_console, "Client lost reserved sound!\n" );
		return;
	}

	pSound->m_iType = bits_SOUND_NONE;

	// now calculate the best target volume for the sound. If the player's weapon
	// is louder than his body/movement, use the weapon volume, else, use the body volume.
	if( FBitSet( pev->flags, FL_ONGROUND ) )
	{
		iBodyVolume = (int)pev->velocity.Length(); 

		// clamp the noise that can be made by the body, in case a push trigger,
		// weapon recoil, or anything shoves the player abnormally fast. 
		if( iBodyVolume > 512 )
		{
			iBodyVolume = 512;
		}
	}
	else
	{
		iBodyVolume = 0;
	}

	if( pev->button & IN_JUMP )
	{
		iBodyVolume += 100;
	}

	// convert player move speed and actions into sound audible by monsters.
	if( m_iWeaponVolume > iBodyVolume )
	{
		m_iTargetVolume = m_iWeaponVolume;

		// OR in the bits for COMBAT sound if the weapon is being louder than the player. 
		pSound->m_iType |= bits_SOUND_COMBAT;
	}
	else
	{
		m_iTargetVolume = iBodyVolume;
	}

	// decay weapon volume over time so bits_SOUND_COMBAT stays set for a while
	m_iWeaponVolume -= (int)( 250 * gpGlobals->frametime );
	if( m_iWeaponVolume < 0 )
	{
		m_iWeaponVolume = 0;
	}

	// if target volume is greater than the player sound's current volume, we paste the new volume in 
	// immediately. If target is less than the current volume, current volume is not set immediately to the
	// lower volume, rather works itself towards target volume over time. This gives monsters a much better chance
	// to hear a sound, especially if they don't listen every frame.
	iVolume = pSound->m_iVolume;

	if( m_iTargetVolume > iVolume )
	{
		iVolume = m_iTargetVolume;
	}
	else if( iVolume > m_iTargetVolume )
	{
		iVolume -= (int)( 250 * gpGlobals->frametime );

		if( iVolume < m_iTargetVolume )
		{
			iVolume = 0;
		}
	}

	if( m_fNoPlayerSound )
	{
		// debugging flag, lets players move around and shoot without monsters hearing.
		iVolume = 0;
	}

	if( gpGlobals->time > m_flStopExtraSoundTime )
	{
		// since the extra sound that a weapon emits only lasts for one client frame, we keep that sound around for a server frame or two 
		// after actual emission to make sure it gets heard.
		m_iExtraSoundTypes = 0;
	}

	if( pSound )
	{
		pSound->m_vecOrigin = pev->origin;
		pSound->m_iType |= ( bits_SOUND_PLAYER | m_iExtraSoundTypes );
		pSound->m_iVolume = iVolume;
	}

	// keep track of virtual muzzle flash
	m_iWeaponFlash -= (int)( 256 * gpGlobals->frametime );
	if( m_iWeaponFlash < 0 )
		m_iWeaponFlash = 0;

	//UTIL_MakeVectors( pev->angles );
	//gpGlobals->v_forward.z = 0;

	// Below are a couple of useful little bits that make it easier to determine just how much noise the 
	// player is making. 
	// UTIL_ParticleEffect( pev->origin + gpGlobals->v_forward * iVolume, g_vecZero, 255, 25 );
	//ALERT( at_console, "%d/%d\n", iVolume, m_iTargetVolume );
}

void CBasePlayer::PostThink()
{
	if( g_fGameOver )
		goto pt_end;	// intermission or finale

	if( !IsAlive() )
		goto pt_end;

	// Handle Tank controlling
	if( m_pTank != 0 )
	{
		// if they've moved too far from the gun,  or selected a weapon, unuse the gun
		if( m_pTank->OnControls( pev ) && !pev->weaponmodel )
		{  
			m_pTank->Use( this, this, USE_SET, 2 );	// try fire the gun
		}
		else
		{
			// they've moved off the platform
			m_pTank->Use( this, this, USE_OFF, 0 );
		}
	}

	// do weapon stuff
	ItemPostFrame();

	// check to see if player landed hard enough to make a sound
	// falling farther than half of the maximum safe distance, but not as far a max safe distance will
	// play a bootscrape sound, and no damage will be inflicted. Fallling a distance shorter than half
	// of maximum safe distance will make no sound. Falling farther than max safe distance will play a 
	// fallpain sound, and damage will be inflicted based on how far the player fell

	if( ( FBitSet( pev->flags, FL_ONGROUND ) ) && ( pev->health > 0 ) && m_flFallVelocity >= PLAYER_FALL_PUNCH_THRESHHOLD )
	{
		// ALERT( at_console, "%f\n", m_flFallVelocity );
		if( pev->watertype == CONTENT_WATER )
		{
			// Did he hit the world or a non-moving entity?
			// BUG - this happens all the time in water, especially when 
			// BUG - water has current force
			// if( !pev->groundentity || VARS(pev->groundentity )->velocity.z == 0 )
				// EMIT_SOUND( ENT( pev ), CHAN_BODY, "player/pl_wade1.wav", 1, ATTN_NORM );
		}
		else if( m_flFallVelocity > PLAYER_MAX_SAFE_FALL_SPEED )
		{
			// after this point, we start doing damage
			float flFallDamage = g_pGameRules->FlPlayerFallDamage( this );

			if( flFallDamage > pev->health )
			{
				//splat
				// note: play on item channel because we play footstep landing on body channel
				EMIT_SOUND( ENT( pev ), CHAN_ITEM, "common/bodysplat.wav", 1, ATTN_NORM );
			}

			if( flFallDamage > 0 )
			{
				TakeDamage( VARS( eoNullEntity ), VARS( eoNullEntity ), flFallDamage, DMG_FALL ); 
				pev->punchangle.x = 0;
			}
		}

		if( IsAlive() )
		{
			SetAnimation( PLAYER_WALK );
		}
	}

	if( FBitSet( pev->flags, FL_ONGROUND ) || pev->waterlevel >= 2 || pev->movetype == MOVETYPE_FLY )
	{
		g_bDoubleJumpUsed[PendingSwitchSlot( this )] = FALSE;
	}

	if( FBitSet( pev->flags, FL_ONGROUND ) )
	{
		if( m_flFallVelocity > 64 && !g_pGameRules->IsMultiplayer() )
		{
			CSoundEnt::InsertSound( bits_SOUND_PLAYER, pev->origin, (int)m_flFallVelocity, 0.2 );
			// ALERT( at_console, "fall %f\n", m_flFallVelocity );
		}
		m_flFallVelocity = 0;
	}

	// select the proper animation for the player character	
	if( IsAlive() )
	{
		Player_UpdateThirdPersonAnims( this );
		if( g_iTPAnimState[ PendingSwitchSlot( this ) ] == TP_ANIM_NONE )
		{
			if( !pev->velocity.x && !pev->velocity.y )
				SetAnimation( PLAYER_IDLE );
			else if( ( pev->velocity.x || pev->velocity.y ) && ( FBitSet( pev->flags, FL_ONGROUND ) ) )
				SetAnimation( PLAYER_WALK );
			else if( pev->waterlevel > 1 )
				SetAnimation( PLAYER_WALK );
		}
	}

	StudioFrameAdvance();
	CheckPowerups( pev );

	UpdatePlayerSound();
pt_end:
	if( pev->deadflag == DEAD_NO )
		m_vecLastViewAngles = pev->angles;
	else
		pev->angles = m_vecLastViewAngles;

	// Track button info so we can detect 'pressed' and 'released' buttons next frame
	m_afButtonLast = pev->button;

#if CLIENT_WEAPONS
	// Decay timers on weapons
	// go through all of the weapons and make a list of the ones to pack
	for( int i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		if( m_rgpPlayerItems[i] )
		{
			CBasePlayerItem *pPlayerItem = m_rgpPlayerItems[i];

			while( pPlayerItem )
			{
				CBasePlayerWeapon *gun;

				gun = (CBasePlayerWeapon *)pPlayerItem->GetWeaponPtr();

				if( gun && gun->UseDecrement() )
				{
					gun->m_flNextPrimaryAttack = Q_max( gun->m_flNextPrimaryAttack - gpGlobals->frametime, -1.0f );
					gun->m_flNextSecondaryAttack = Q_max( gun->m_flNextSecondaryAttack - gpGlobals->frametime, -0.001f );

					if( gun->m_flTimeWeaponIdle != 1000.0f )
					{
						gun->m_flTimeWeaponIdle = Q_max( gun->m_flTimeWeaponIdle - gpGlobals->frametime, -0.001f );
					}

					if( gun->pev->fuser1 != 1000.0f )
					{
						gun->pev->fuser1 = Q_max( gun->pev->fuser1 - gpGlobals->frametime, -0.001f );
					}

					// Only decrement if not flagged as NO_DECREMENT
					/*if( gun->m_flPumpTime != 1000.0f )
					{
						gun->m_flPumpTime = Q_max( gun->m_flPumpTime - gpGlobals->frametime, -0.001f );
					}*/
				}

				pPlayerItem = pPlayerItem->m_pNext;
			}
		}
	}

	m_flNextAttack -= gpGlobals->frametime;
	if( m_flNextAttack < -0.001f )
		m_flNextAttack = -0.001f;
	
	if( m_flNextAmmoBurn != 1000.0f )
	{
		m_flNextAmmoBurn -= gpGlobals->frametime;

		if( m_flNextAmmoBurn < -0.001f )
			m_flNextAmmoBurn = -0.001f;
	}

	if( m_flAmmoStartCharge != 1000.0f )
	{
		m_flAmmoStartCharge -= gpGlobals->frametime;

		if( m_flAmmoStartCharge < -0.001f )
			m_flAmmoStartCharge = -0.001f;
	}
#else
	return;
#endif
}

// checks if the spot is clear of players
BOOL IsSpawnPointValid( CBaseEntity *pPlayer, CBaseEntity *pSpot )
{
	CBaseEntity *ent = NULL;

	if( !pSpot->IsTriggered( pPlayer ) )
	{
		return FALSE;
	}

	while( ( ent = UTIL_FindEntityInSphere( ent, pSpot->pev->origin, 128 ) ) != NULL )
	{
		// if ent is a client, don't spawn on 'em
		if( ent->IsPlayer() && ent != pPlayer )
			return FALSE;
	}

	return TRUE;
}

DLL_GLOBAL CBaseEntity	*g_pLastSpawn;
inline int FNullEnt( CBaseEntity *ent ) { return ( ent == NULL ) || FNullEnt( ent->edict() ); }

/*
============
EntSelectSpawnPoint

Returns the entity to spawn at

USES AND SETS GLOBAL g_pLastSpawn
============
*/
edict_t *EntSelectSpawnPoint( CBaseEntity *pPlayer )
{
	CBaseEntity *pSpot;
	edict_t *player;

	int nNumRandomSpawnsToTry = 10;

	player = pPlayer->edict();

	// choose a info_player_deathmatch point
	if( g_pGameRules->IsCoOp() )
	{
		pSpot = UTIL_FindEntityByClassname( g_pLastSpawn, "info_player_coop" );
		if( !FNullEnt( pSpot ) )
			goto ReturnSpot;
		pSpot = UTIL_FindEntityByClassname( g_pLastSpawn, "info_player_start" );
		if( !FNullEnt(pSpot) ) 
			goto ReturnSpot;
	}
	else if( g_pGameRules->IsDeathmatch() )
	{
		if( !g_pLastSpawn )
		{
			nNumRandomSpawnsToTry = 0;
			CBaseEntity* pEnt = 0;

			while( ( pEnt = UTIL_FindEntityByClassname( pEnt, "info_player_deathmatch" )))
				nNumRandomSpawnsToTry++;
		}

		pSpot = g_pLastSpawn;
		// Randomize the start spot
		for( int i = RANDOM_LONG( 1, nNumRandomSpawnsToTry - 1 ); i > 0; i-- )
			pSpot = UTIL_FindEntityByClassname( pSpot, "info_player_deathmatch" );
		if( FNullEnt( pSpot ) )  // skip over the null point
			pSpot = UTIL_FindEntityByClassname( pSpot, "info_player_deathmatch" );

		CBaseEntity *pFirstSpot = pSpot;

		do 
		{
			if( pSpot )
			{
				// check if pSpot is valid
				if( IsSpawnPointValid( pPlayer, pSpot ) )
				{
					if( pSpot->pev->origin == Vector( 0, 0, 0 ) )
					{
						pSpot = UTIL_FindEntityByClassname( pSpot, "info_player_deathmatch" );
						continue;
					}

					// if so, go to pSpot
					goto ReturnSpot;
				}
			}
			// increment pSpot
			pSpot = UTIL_FindEntityByClassname( pSpot, "info_player_deathmatch" );
		} while( pSpot != pFirstSpot ); // loop if we're not back to the start

		// we haven't found a place to spawn yet,  so kill any guy at the first spawn point and spawn there
		if( !FNullEnt( pSpot ) )
		{
			CBaseEntity *ent = NULL;
			while( ( ent = UTIL_FindEntityInSphere( ent, pSpot->pev->origin, 128 ) ) != NULL )
			{
				// if ent is a client, kill em (unless they are ourselves)
				if( ent->IsPlayer() && !(ent->edict() == player) )
					ent->TakeDamage( VARS( INDEXENT( 0 ) ), VARS( INDEXENT( 0 ) ), 300, DMG_GENERIC );
			}
			goto ReturnSpot;
		}
	}

	// If startspot is set, (re)spawn there.
	if( FStringNull( gpGlobals->startspot ) || (STRING( gpGlobals->startspot ) )[0] == '\0')
	{
		pSpot = UTIL_FindEntityByClassname( NULL, "info_player_start" );
		if( !FNullEnt( pSpot ) )
			goto ReturnSpot;
	}
	else
	{
		pSpot = UTIL_FindEntityByTargetname( NULL, STRING( gpGlobals->startspot ) );
		if( !FNullEnt( pSpot ) )
			goto ReturnSpot;
	}

ReturnSpot:
	if( FNullEnt( pSpot ) )
	{
		ALERT( at_error, "PutClientInServer: no info_player_start on level\n" );
		return INDEXENT( 0 );
	}

	g_pLastSpawn = pSpot;
	return pSpot->edict();
}

void CBasePlayer::Spawn( void )
{
	ClearPendingSwitch( this );
	ResetSprintAndRegen( this );
	g_bDoubleJumpUsed[PendingSwitchSlot( this )] = FALSE;
	STOP_SOUND( ENT( pev ), CHAN_STATIC, "player/tinnitus.wav" );
	STOP_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/gameover.wav" );
	STOP_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/sonic_drown.wav" );
	CLIENT_COMMAND( edict(), "cl_hloe_screen_blur 0\n" );
	CLIENT_COMMAND( edict(), "_gameover_hide\n" );
	UTIL_ScreenFade( this, Vector( 0, 0, 0 ), 0.35f, 0.0f, 255, FFADE_IN );
	m_flStartCharge = gpGlobals->time;
	pev->classname = MAKE_STRING( "player" );
	pev->health = 250;
	pev->armorvalue = 0;
	pev->takedamage = DAMAGE_AIM;
	pev->solid = SOLID_SLIDEBOX;
	pev->movetype = MOVETYPE_WALK;
	pev->max_health = pev->health;
	pev->flags &= FL_PROXY;	// keep proxy flag sey by engine
	pev->flags |= FL_CLIENT;
	pev->air_finished = gpGlobals->time + 12;
	pev->dmg = 2;				// initial water damage
	pev->effects = 0;
	pev->deadflag = DEAD_NO;
	pev->dmg_take = 0;
	pev->dmg_save = 0;
	pev->friction = 1.0f;
	pev->gravity = 1.0f;
	m_bitsHUDDamage = -1;
	m_bitsDamageType = 0;
	m_afPhysicsFlags = 0;
	m_fLongJump = FALSE;// no longjump module. 

	g_engfuncs.pfnSetPhysicsKeyValue( edict(), "slj", "0" );
	g_engfuncs.pfnSetPhysicsKeyValue( edict(), "hl", "1" );
	g_engfuncs.pfnSetPhysicsKeyValue( edict(), "fr", "1" );
	g_engfuncs.pfnSetPhysicsKeyValue( edict(), "bj", bhopcap.value ? "0" : "1" );

	pev->fov = m_iFOV = 0;// init field of view.
	m_iClientFOV = -1; // make sure fov reset is sent

	m_flNextDecalTime = 0;// let this player decal as soon as he spawns.

	m_flgeigerDelay = gpGlobals->time + 2.0f;	// wait a few seconds until user-defined message registrations
							// are recieved by all clients

	m_flTimeStepSound = 0;
	m_iStepLeft = 0;
	m_flFieldOfView = 0.5f;// some monsters use this to determine whether or not the player is looking at them.

	m_bloodColor = BLOOD_COLOR_RED;
	m_flNextAttack = UTIL_WeaponTimeBase();
	StartSneaking();

	m_iFlashBattery = 99;
	m_flFlashLightTime = 1; // force first message

	// dont let uninitialized value here hurt the player
	m_flFallVelocity = 0;

	g_pGameRules->SetDefaultPlayerTeam( this );
	g_pGameRules->GetPlayerSpawnSpot( this );

	SET_MODEL( ENT( pev ), "models/player.mdl" );
	g_ulModelIndexPlayer = pev->modelindex;
	pev->sequence = LookupActivity( ACT_IDLE );

	if( FBitSet( pev->flags, FL_DUCKING ) ) 
		UTIL_SetSize( pev, VEC_DUCK_HULL_MIN, VEC_DUCK_HULL_MAX );
	else
		UTIL_SetSize( pev, VEC_HULL_MIN, VEC_HULL_MAX );

	pev->view_ofs = VEC_VIEW;
	Precache();
	m_HackedGunPos = Vector( 0, 32, 0 );

	if( m_iPlayerSound == SOUNDLIST_EMPTY )
	{
		ALERT( at_console, "Couldn't alloc player sound slot!\n" );
	}

	m_fNoPlayerSound = FALSE;// normal sound behavior.

	m_pLastItem = NULL;
	m_fInitHUD = TRUE;
	m_iClientHideHUD = -1;  // force this to be recalculated
	m_fWeapon = FALSE;
	m_pClientActiveItem = NULL;
	m_iClientBattery = -1;

	// reset all ammo values to 0
	for( int i = 0; i < MAX_AMMO_SLOTS; i++ )
	{
		m_rgAmmo[i] = 0;
		m_rgAmmoLast[i] = 0;  // client ammo values also have to be reset  (the death hud clear messages does on the client side)
	}

	m_lastx = m_lasty = 0;

	m_flNextChatTime = gpGlobals->time;

	SET_VIEW(edict(), edict());

	g_pGameRules->PlayerSpawn( this );
	if( strnicmp( STRING( gpGlobals->mapname ), "c0a0", 4 ) != 0 )
	{
		// Entrega primero el traje y la palanca al entrar al mapa
		if( !( pev->weapons & ( 1 << WEAPON_SUIT ) ) )
			GiveNamedItem( "item_suit" );
		GiveNamedItem( "weapon_crowbar" );

		// Regalo al respawnear: 1 bateria para escudo (+15) y 5 balas explosivas de MP5
		if( ( pev->weapons & ( 1 << WEAPON_SUIT ) ) && pev->armorvalue < MAX_NORMAL_BATTERY )
			GiveNamedItem( "item_battery" );
		else if( !( pev->weapons & ( 1 << WEAPON_SUIT ) ) )
			pev->armorvalue = Q_min( pev->armorvalue + 15.0f, 100.0f );

		GiveAmmo( 5, "ARgrenades", M203_GRENADE_MAX_CARRY );

		// Inmoviliza al jugador mientras dura la camara de respawn (5.00 seg)
		int slot = PendingSwitchSlot( this );
		g_flRespawnUnfreezeTime[slot] = gpGlobals->time + 5.00f;
		EnableControl( FALSE );
		m_flNextAttack = UTIL_WeaponTimeBase() + 5.00f;
		CLIENT_COMMAND( edict(), "_respawncam\n" );
	}
}

void CBasePlayer::Precache( void )
{
	// in the event that the player JUST spawned, and the level node graph
	// was loaded, fix all of the node graph pointers before the game starts.

	// !!!BUGBUG - now that we have multiplayer, this needs to be moved!
	if( WorldGraph.m_fGraphPresent && !WorldGraph.m_fGraphPointersSet )
	{
		if( !WorldGraph.FSetGraphPointers() )
		{
			ALERT( at_console, "**Graph pointers were not set!\n" );
		}
		else
		{
			ALERT( at_console, "**Graph Pointers Set!\n" );
		}
	}

	// SOUNDS / MODELS ARE PRECACHED in ClientPrecache() (game specific)
	// because they need to precache before any clients have connected

	// init geiger counter vars during spawn and each time
	// we cross a level transition

	m_flgeigerRange = 1000;
	m_igeigerRangePrev = 1000;

	m_bitsHUDDamage = -1;

	m_iClientBattery = -1;

	m_flFlashLightTime = 1;
	PRECACHE_SOUND( "player/gordon/gameover.wav" );
	PRECACHE_SOUND( "player/gordon/armor_empty.wav" );
	PRECACHE_SOUND( "player/gordon/painfire.wav" );
	PRECACHE_SOUND( "player/gordon/sonic_drown.wav" );
	PRECACHE_SOUND( "player/gordon/drown_pain1.wav" );
	PRECACHE_SOUND( "player/gordon/drown_pain2.wav" );
	PRECACHE_SOUND( "player/gordon/drown_pain3.wav" );
	PRECACHE_SOUND( "player/tinnitus.wav" );
	PRECACHE_SOUND( "misc/respawn_turn.wav" );
	PRECACHE_SOUND( "misc/respawn_zoom.wav" );
	PRECACHE_SOUND( "player/breathe1.wav" );
	PRECACHE_SOUND( "player/CorazonLatiendo.wav" );
	PRECACHE_SOUND( "misc/headshot.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/contrattack.wav" );
	PRECACHE_SOUND( "misc/contra_alerta.wav" );
	PRECACHE_SOUND( "player/gordon/kickmiss.wav" );
	PRECACHE_SOUND( "player/gordon/kickhit.wav" );
	PRECACHE_SOUND( "player/gordon/kickmissbatery.wav" );
	PRECACHE_SOUND( "player/gordon/kickhitbatery.wav" );
	PRECACHE_SOUND( "player/gordon/kickcounter.wav" );
	PRECACHE_SOUND( "player/gordon/doublejump.wav" );
	PRECACHE_MODEL( "models/v_kick.mdl" );
	PRECACHE_SOUND( "weapons/pl_addsilencer.wav" );
	PRECACHE_SOUND( "misc/gangnam_style.wav" );

	m_iTrain |= TRAIN_NEW;

	// Make sure any necessary user messages have been registered
	LinkUserMessages();

	m_iUpdateTime = 5;  // won't update for 1/2 a second

	if( gInitHUD )
		m_fInitHUD = TRUE;

	pev->fov = m_iFOV;	// Vit_amiN: restore the FOV on level change or map/saved game load
}

int CBasePlayer::Save( CSave &save )
{
	if( !CBaseMonster::Save( save ) )
		return 0;

	return save.WriteFields( "PLAYER", this, m_playerSaveData, ARRAYSIZE( m_playerSaveData ) );
}

//
// Marks everything as new so the player will resend this to the hud.
//
void CBasePlayer::RenewItems( void )
{

}

int CBasePlayer::Restore( CRestore &restore )
{
	if( !CBaseMonster::Restore( restore ) )
		return 0;

	int status = restore.ReadFields( "PLAYER", this, m_playerSaveData, ARRAYSIZE( m_playerSaveData ) );

	SAVERESTOREDATA *pSaveData = (SAVERESTOREDATA *)gpGlobals->pSaveData;
	// landmark isn't present.
	if( !pSaveData->fUseLandmark )
	{
		ALERT( at_console, "No Landmark:%s\n", pSaveData->szLandmarkName );

		// default to normal spawn
		edict_t *pentSpawnSpot = EntSelectSpawnPoint( this );
		pev->origin = VARS( pentSpawnSpot )->origin + Vector( 0, 0, 1 );
		pev->angles = VARS( pentSpawnSpot )->angles;
	}
	pev->v_angle.z = 0;	// Clear out roll
	pev->angles = pev->v_angle;

	pev->fixangle = TRUE;           // turn this way immediately

	// Copied from spawn() for now
	m_bloodColor = BLOOD_COLOR_RED;

	g_ulModelIndexPlayer = pev->modelindex;

	if( FBitSet( pev->flags, FL_DUCKING ) )
	{
		// Use the crouch HACK
		//FixPlayerCrouchStuck( edict() );
		// Don't need to do this with new player prediction code.
		UTIL_SetSize( pev, VEC_DUCK_HULL_MIN, VEC_DUCK_HULL_MAX );
	}
	else
	{
		UTIL_SetSize( pev, VEC_HULL_MIN, VEC_HULL_MAX );
	}

	g_engfuncs.pfnSetPhysicsKeyValue( edict(), "hl", "1" );

	if( m_fLongJump )
	{
		g_engfuncs.pfnSetPhysicsKeyValue( edict(), "slj", "1" );
	}
	else
	{
		g_engfuncs.pfnSetPhysicsKeyValue( edict(), "slj", "0" );
	}

	RenewItems();

#if CLIENT_WEAPONS
	// HACK:	This variable is saved/restored in CBaseMonster as a time variable, but we're using it
	//			as just a counter.  Ideally, this needs its own variable that's saved as a plain float.
	//			Barring that, we clear it out here instead of using the incorrect restored time value.
	m_flNextAttack = UTIL_WeaponTimeBase();
#endif
	if( m_flFlashLightTime == 0.0f )
		m_flFlashLightTime = 1.0f;

	m_nCustomSprayFrames = -1;

int slot = PendingSwitchSlot( this );
	g_bPlayerSprinting[slot] = FALSE;
	g_bPlayerAiming[slot] = FALSE;
	g_bPlayerRegening[slot] = FALSE;
	g_flSprintArmorCarry[slot] = 0.0f;
	g_flSprintLastTick[slot] = gpGlobals->time;
	g_flPlayerLastDamage[slot] = 0.0f;
	g_flPlayerNextRegen[slot] = 0.0f;
	g_flPlayerNextBreathe[slot] = 0.0f;
	g_bPlayerWasLowHP[slot] = FALSE;
	g_flPlayerNextHeartbeat[slot] = 0.0f;
	g_bPlayerHeartbeat[slot] = FALSE;
	g_flRespawnUnfreezeTime[slot] = 0.0f;
	g_bImmortalPending[slot] = FALSE;
	g_flImmortalEndTime[slot] = 0.0f;
	g_iImmortalLastSec[slot] = 0;
	g_flShieldEndTime[slot] = 0.0f;
	g_iShieldLastSec[slot] = 0;
	g_bShieldBtnShown[slot] = FALSE;
	if( g_flShieldCooldownEnd[slot] > gpGlobals->time + SHIELD_COOLDOWN )
		g_flShieldCooldownEnd[slot] = gpGlobals->time;
	g_bDiedDrowned[slot] = FALSE;
	StopDrownSequence( this, TRUE );
	STOP_SOUND( ENT( pev ), CHAN_STATIC, "player/breathe1.wav" );
	STOP_SOUND( ENT( pev ), CHAN_STATIC, "player/CorazonLatiendo.wav" );
	STOP_SOUND( ENT( pev ), CHAN_STREAM, "player/gordon/sonic_drown.wav" );
	CLIENT_COMMAND( edict(), "cl_hloe_screen_blur 0\n" );
	CLIENT_COMMAND( edict(), "_gameover_hide\n" );
	
UTIL_ScreenFade( this, Vector( 0, 0, 0 ), 0.35f, 0.0f, 255, FFADE_IN );
	ResetCounterAttack( this );
	Player_ResetKickAndTP( this );

	return status;
}

void CBasePlayer::SelectNextItem( int iItem )
{
	CBasePlayerItem *pItem;

	pItem = m_rgpPlayerItems[iItem];

	if( !pItem )
		return;

	if( pItem == m_pActiveItem )
	{
		// select the next one in the chain
		pItem = m_pActiveItem->m_pNext; 
		if( !pItem )
		{
			return;
		}

		CBasePlayerItem *pLast;
		pLast = pItem;
		while( pLast->m_pNext )
			pLast = pLast->m_pNext;

		// relink chain
		pLast->m_pNext = m_pActiveItem;
		m_pActiveItem->m_pNext = NULL;
		m_rgpPlayerItems[iItem] = pItem;
	}
    if( g_bContraActive[ PendingSwitchSlot( this ) ] )
		return;
	ResetAutoaim();

	// FIX, this needs to queue them up and delay
	if( m_pActiveItem )
	{
		m_pActiveItem->Holster();
	}

	m_pActiveItem = pItem;

	if( m_pActiveItem )
	{
		m_pActiveItem->Deploy();
		m_pActiveItem->UpdateItemInfo();
	}
}

void CBasePlayer::SelectItem( const char *pstr )
{
	if( !pstr )
		return;

	CBasePlayerItem *pItem = NULL;

	for( int i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		if( m_rgpPlayerItems[i] )
		{
			pItem = m_rgpPlayerItems[i];

			while( pItem )
			{
				if( FClassnameIs( pItem->pev, pstr ) )
					break;
				pItem = pItem->m_pNext;
			}
		}

		if( pItem )
			break;
	}

	if( !pItem )
		return;

	if( pItem == m_pActiveItem )
		return;

	if( !pItem->CanDeploy())
		return;

	ResetAutoaim();

	if ( m_pActiveItem )
	{
		StartDelayedSwitch( this, pItem );
		return;
	}

	m_pLastItem = m_pActiveItem;
	m_pActiveItem = pItem;

	if ( m_pActiveItem )
	{
		m_pActiveItem->pev->oldbuttons = 1;
		m_pActiveItem->Deploy();
		m_pActiveItem->pev->oldbuttons = 0;
	}
}

void CBasePlayer::SelectLastItem( void )
{
	if( !m_pLastItem )
	{
		return;
	}

	if( m_pActiveItem && !m_pActiveItem->CanHolster() )
	{
		return;
	}

	if( !m_pLastItem->CanDeploy())
		return;
    if( g_bContraActive[ PendingSwitchSlot( this ) ] )
		return;
	ResetAutoaim();

	// lastinv: cambio instantaneo sin animacion ni espera de holster
	ClearPendingSwitch( this );

	CBasePlayerItem *pTemp = m_pActiveItem;
	if( pTemp )
	{
		pTemp->Holster();
	}

	m_pActiveItem = m_pLastItem;
	m_pLastItem = pTemp;

	m_flNextAttack = UTIL_WeaponTimeBase();
	m_pActiveItem->pev->oldbuttons = 1;
	m_pActiveItem->Deploy();
	m_pActiveItem->pev->oldbuttons = 0;

	m_pActiveItem->UpdateItemInfo();
}

//==============================================
// HasWeapons - do I have any weapons at all?
//==============================================
BOOL CBasePlayer::HasWeapons( void )
{
	int i;

	for( i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		if( m_rgpPlayerItems[i] )
		{
			return TRUE;
		}
	}

	return FALSE;
}

void CBasePlayer::SelectPrevItem( int iItem )
{
}

const char *CBasePlayer::TeamID( void )
{
	if( pev == NULL )		// Not fully connected yet
		return "";

	// return their team name
	return m_szTeamName;
}

//==============================================
// !!!UNDONE:ultra temporary SprayCan entity to apply
// decal frame at a time. For PreAlpha CD
//==============================================
class CSprayCan : public CBaseEntity
{
public:
	void Spawn( entvars_t *pevOwner );
	void Think( void );

	virtual int ObjectCaps( void ) { return FCAP_DONT_SAVE; }
};

void CSprayCan::Spawn( entvars_t *pevOwner )
{
	pev->origin = pevOwner->origin + Vector( 0, 0, 32 );
	pev->angles = pevOwner->v_angle;
	pev->owner = ENT( pevOwner );
	pev->frame = 0;

	pev->nextthink = gpGlobals->time + 0.1f;
	EMIT_SOUND( ENT( pev ), CHAN_VOICE, "player/sprayer.wav", 1, ATTN_NORM );
}

void CSprayCan::Think( void )
{
	TraceResult tr;
	int playernum;
	int nFrames;
	CBasePlayer *pPlayer;

	pPlayer = (CBasePlayer *)GET_PRIVATE( pev->owner );

	if( pPlayer )
		nFrames = pPlayer->GetCustomDecalFrames();
	else
		nFrames = -1;

	playernum = ENTINDEX( pev->owner );

	// ALERT( at_console, "Spray by player %i, %i of %i\n", playernum, (int)( pev->frame + 1 ), nFrames );

	UTIL_MakeVectors( pev->angles );
	UTIL_TraceLine( pev->origin, pev->origin + gpGlobals->v_forward * 128, ignore_monsters, pev->owner, & tr );

	// No customization present.
	if( nFrames == -1 )
	{
		UTIL_DecalTrace( &tr, DECAL_LAMBDA6 );
		UTIL_Remove( this );
	}
	else
	{
		UTIL_PlayerDecalTrace( &tr, playernum, (int)pev->frame, TRUE );
		// Just painted last custom frame.
		if( pev->frame++ >= ( nFrames - 1 ) )
			UTIL_Remove( this );
	}

	pev->nextthink = gpGlobals->time + 0.1f;
}

class CBloodSplat : public CBaseEntity
{
public:
	void Spawn( entvars_t *pevOwner );
	void Spray( void );
};

void CBloodSplat::Spawn( entvars_t *pevOwner )
{
	pev->origin = pevOwner->origin + Vector( 0, 0, 32 );
	pev->angles = pevOwner->v_angle;
	pev->owner = ENT( pevOwner );

	SetThink( &CBloodSplat::Spray );
	pev->nextthink = gpGlobals->time + 0.1f;
}

void CBloodSplat::Spray( void )
{
	TraceResult tr;	

	UTIL_MakeVectors( pev->angles );
	UTIL_TraceLine( pev->origin, pev->origin + gpGlobals->v_forward * 128, ignore_monsters, pev->owner, & tr );

	UTIL_BloodDecalTrace( &tr, BLOOD_COLOR_RED );

	SetThink( &CBaseEntity::SUB_Remove );
	pev->nextthink = gpGlobals->time + 0.1f;
}

//==============================================
void CBasePlayer::GiveNamedItem( const char *pszName )
{
	edict_t	*pent;

	int istr = MAKE_STRING( pszName );

	pent = CREATE_NAMED_ENTITY( istr );
	if( FNullEnt( pent ) )
	{
		ALERT( at_console, "NULL Ent in GiveNamedItem!\n" );
		return;
	}
	VARS( pent )->origin = pev->origin;
	pent->v.spawnflags |= SF_NORESPAWN;

	DispatchSpawn( pent );
	DispatchTouch( pent, ENT( pev ) );
}

CBaseEntity *FindEntityForward( CBaseEntity *pMe )
{
	TraceResult tr;

	UTIL_MakeVectors( pMe->pev->v_angle );
	UTIL_TraceLine( pMe->pev->origin + pMe->pev->view_ofs,pMe->pev->origin + pMe->pev->view_ofs + gpGlobals->v_forward * 8192,dont_ignore_monsters, pMe->edict(), &tr );
	if( tr.flFraction != 1.0f && !FNullEnt( tr.pHit ) )
	{
		CBaseEntity *pHit = CBaseEntity::Instance( tr.pHit );
		return pHit;
	}
	return NULL;
}

BOOL CBasePlayer::FlashlightIsOn( void )
{
	return FBitSet( pev->effects, EF_DIMLIGHT );
}

void CBasePlayer::FlashlightTurnOn( void )
{
	if( !g_pGameRules->FAllowFlashlight() )
	{
		return;
	}

	if( (pev->weapons & ( 1 << WEAPON_SUIT ) ) )
	{
		EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, SOUND_FLASHLIGHT_ON, 1.0, ATTN_NORM, 0, PITCH_NORM );
		SetBits( pev->effects, EF_DIMLIGHT );
		MESSAGE_BEGIN( MSG_ONE, gmsgFlashlight, NULL, pev );
			WRITE_BYTE( 1 );
			WRITE_BYTE( m_iFlashBattery );
		MESSAGE_END();

		m_flFlashLightTime = FLASH_DRAIN_TIME + gpGlobals->time;
	}
}

void CBasePlayer::FlashlightTurnOff( void )
{
	EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, SOUND_FLASHLIGHT_OFF, 1.0, ATTN_NORM, 0, PITCH_NORM );
	ClearBits( pev->effects, EF_DIMLIGHT );
	MESSAGE_BEGIN( MSG_ONE, gmsgFlashlight, NULL, pev );
		WRITE_BYTE( 0 );
		WRITE_BYTE( m_iFlashBattery );
	MESSAGE_END();

	m_flFlashLightTime = FLASH_CHARGE_TIME + gpGlobals->time;
}

/*
===============
ForceClientDllUpdate

When recording a demo, we need to have the server tell us the entire client state
so that the client side .dll can behave correctly.
Reset stuff so that the state is transmitted.
===============
*/
void CBasePlayer::ForceClientDllUpdate( void )
{
	m_iClientHealth = -1;
	m_iClientBattery = -1;
	m_iClientHideHUD = -1;	// Vit_amiN: forcing to update
	m_iClientFOV = -1;	// Vit_amiN: force client weapons to be sent
	m_iTrain |= TRAIN_NEW;  // Force new train message.
	m_fWeapon = FALSE;          // Force weapon send
	m_fKnownItem = FALSE;    // Force weaponinit messages.
	m_fInitHUD = TRUE;		// Force HUD gmsgResetHUD message
	memset( m_rgAmmoLast, 0, sizeof( m_rgAmmoLast )); // a1ba: Force update AmmoX



	// Now force all the necessary messages
	//  to be sent.
	UpdateClientData();
}

/*
============
ImpulseCommands
============
*/
extern cvar_t *g_enable_cheats;

void CBasePlayer::ImpulseCommands()
{
	TraceResult tr;// UNDONE: kill me! This is temporary for PreAlpha CDs

	// Handle use events
	PlayerUse();

	int iImpulse = (int)pev->impulse;
	switch( iImpulse )
	{
	case 99:
		int iOn;

		if( !gmsgLogo )
		{
			iOn = 1;
			gmsgLogo = REG_USER_MSG( "Logo", 1 );
		} 
		else 
		{
			iOn = 0;
		}

		ASSERT( gmsgLogo > 0 );

		// send "health" update message
		MESSAGE_BEGIN( MSG_ONE, gmsgLogo, NULL, pev );
			WRITE_BYTE( iOn );
		MESSAGE_END();

		if(!iOn)
			gmsgLogo = 0;
		break;
	case 100:
        // temporary flashlight for level designers
		if( FlashlightIsOn() )
		{
			FlashlightTurnOff();
		}
		else 
		{
			FlashlightTurnOn();
		}
		break;
	case 201:
		// paint decal
		if( gpGlobals->time < m_flNextDecalTime )
		{
			// too early!
			break;
		}

		UTIL_MakeVectors( pev->v_angle );
		UTIL_TraceLine( pev->origin + pev->view_ofs, pev->origin + pev->view_ofs + gpGlobals->v_forward * 128, ignore_monsters, ENT( pev ), &tr );

		if( tr.flFraction != 1.0f )
		{
			// line hit something, so paint a decal
			m_flNextDecalTime = gpGlobals->time + decalfrequency.value;
			CSprayCan *pCan = GetClassPtr( (CSprayCan *)NULL );
			pCan->Spawn( pev );
		}
		break;
	default:
		// check all of the cheat impulse commands now
		CheatImpulseCommands( iImpulse );
		break;
	}

	pev->impulse = 0;
}

//=========================================================
//=========================================================
void CBasePlayer::CheatImpulseCommands( int iImpulse )
{
#if !HLDEMO_BUILD
	if( g_enable_cheats->value == 0 )
	{
		return;
	}

	CBaseEntity *pEntity;
	TraceResult tr;

	switch( iImpulse )
	{
	case 76:
		if( !giPrecacheGrunt )
		{
			giPrecacheGrunt = 1;
			ALERT( at_console, "You must now restart to use Grunt-o-matic.\n" );
		}
		else
		{
			UTIL_MakeVectors( Vector( 0, pev->v_angle.y, 0 ) );
			Create( "monster_human_grunt", pev->origin + gpGlobals->v_forward * 128, pev->angles );
		}
		break;
			case 123:
		GiveNamedItem( "item_suit" );
		GiveNamedItem( "weapon_crowbar" );
		GiveNamedItem( "weapon_9mmhandgun" );
		GiveNamedItem( "ammo_9mmclip" );
		GiveNamedItem( "weapon_shotgun" );
		GiveNamedItem( "ammo_buckshot" );
		GiveNamedItem( "weapon_9mmAR" );
		GiveNamedItem( "ammo_9mmAR" );
		GiveNamedItem( "weapon_handgrenade" );
		break;

	case 101:
		gEvilImpulse101 = TRUE;
		GiveNamedItem( "item_suit" );
		GiveNamedItem( "item_battery" );
		GiveNamedItem( "weapon_crowbar" );
		GiveNamedItem( "weapon_9mmhandgun" );
		GiveNamedItem( "ammo_9mmclip" );
		GiveNamedItem( "weapon_shotgun" );
		GiveNamedItem( "ammo_buckshot" );
		GiveNamedItem( "weapon_9mmAR" );
		GiveNamedItem( "ammo_9mmAR" );
		GiveNamedItem( "ammo_ARgrenades" );
		GiveNamedItem( "weapon_handgrenade" );
		GiveNamedItem( "weapon_tripmine" );
#if !OEM_BUILD
		GiveNamedItem( "weapon_357" );
		GiveNamedItem( "ammo_357" );
		GiveNamedItem( "weapon_crossbow" );
		GiveNamedItem( "ammo_crossbow" );
		GiveNamedItem( "weapon_egon" );
		GiveNamedItem( "weapon_gauss" );
		GiveNamedItem( "ammo_gaussclip" );
		GiveNamedItem( "weapon_rpg" );
		GiveNamedItem( "ammo_rpgclip" );
		GiveNamedItem( "weapon_satchel" );
		GiveNamedItem( "weapon_snark" );
		GiveNamedItem( "weapon_hornetgun" );
#endif
		gEvilImpulse101 = FALSE;
		break;
	case 102:
		// Gibbage!!!
		CGib::SpawnRandomGibs( pev, 1, 1 );
		break;
	case 103:
		// What the hell are you doing?
		pEntity = FindEntityForward( this );
		if( pEntity )
		{
			CBaseMonster *pMonster = pEntity->MyMonsterPointer();
			if( pMonster )
				pMonster->ReportAIState();
		}
		break;
	case 104:
		// Dump all of the global state varaibles (and global entity names)
		gGlobalState.DumpGlobals();
		break;
	case 105:// player makes no sound for monsters to hear.
		if( m_fNoPlayerSound )
		{
			ALERT( at_console, "Player is audible\n" );
			m_fNoPlayerSound = FALSE;
		}
		else
		{
			ALERT( at_console, "Player is silent\n" );
			m_fNoPlayerSound = TRUE;
		}
		break;
	case 106:
		// Give me the classname and targetname of this entity.
		pEntity = FindEntityForward( this );
		if( pEntity )
		{
			ALERT( at_console, "Classname: %s", STRING( pEntity->pev->classname ) );

			if( !FStringNull( pEntity->pev->targetname ) )
			{
				ALERT( at_console, " - Targetname: %s\n", STRING( pEntity->pev->targetname ) );
			}
			else
			{
				ALERT( at_console, " - TargetName: No Targetname\n" );
			}

			ALERT( at_console, "Model: %s\n", STRING( pEntity->pev->model ) );
			if( pEntity->pev->globalname )
				ALERT( at_console, "Globalname: %s\n", STRING( pEntity->pev->globalname ) );
		}
		break;
	case 107:
		{
			//TraceResult tr;

			edict_t *pWorld = g_engfuncs.pfnPEntityOfEntIndex( 0 );

			Vector start = pev->origin + pev->view_ofs;
			Vector end = start + gpGlobals->v_forward * 1024;
			UTIL_TraceLine( start, end, ignore_monsters, edict(), &tr );
			if( tr.pHit )
				pWorld = tr.pHit;
			const char *pTextureName = TRACE_TEXTURE( pWorld, start, end );
			if( pTextureName )
				ALERT( at_console, "Texture: %s\n", pTextureName );
		}
		break;
	case 195:
		// show shortest paths for entire level to nearest node
		{
			Create( "node_viewer_fly", pev->origin, pev->angles );
		}
		break;
	case 196:
		// show shortest paths for entire level to nearest node
		{
			Create( "node_viewer_large", pev->origin, pev->angles );
		}
		break;
	case 197:
		// show shortest paths for entire level to nearest node
		{
			Create( "node_viewer_human", pev->origin, pev->angles );
		}
		break;
	case 199:
		// show nearest node and all connections
		{
			ALERT( at_console, "%d\n", WorldGraph.FindNearestNode( pev->origin, bits_NODE_GROUP_REALM ) );
			WorldGraph.ShowNodeConnections( WorldGraph.FindNearestNode( pev->origin, bits_NODE_GROUP_REALM ) );
		}
		break;
	case 202:
		// Random blood splatter
		UTIL_MakeVectors( pev->v_angle );
		UTIL_TraceLine( pev->origin + pev->view_ofs, pev->origin + pev->view_ofs + gpGlobals->v_forward * 128, ignore_monsters, ENT( pev ), &tr );

		if( tr.flFraction != 1.0f )
		{
			// line hit something, so paint a decal
			CBloodSplat *pBlood = GetClassPtr( (CBloodSplat *)NULL );
			pBlood->Spawn( pev );
		}
		break;
	case 203:
		// remove creature.
		pEntity = FindEntityForward( this );
		if( pEntity )
		{
			if( pEntity->pev->takedamage )
				pEntity->SetThink( &CBaseEntity::SUB_Remove );
		}
		break;
	}
#endif	// HLDEMO_BUILD
}

//
// Add a weapon to the player (Item == Weapon == Selectable Object)
//
int CBasePlayer::AddPlayerItem( CBasePlayerItem *pItem )
{
	CBasePlayerItem *pInsert;

	pInsert = m_rgpPlayerItems[pItem->iItemSlot()];

	while( pInsert )
	{
		if( FClassnameIs( pInsert->pev, STRING( pItem->pev->classname ) ) )
		{
			if( pItem->AddDuplicate( pInsert ) )
			{
				g_pGameRules->PlayerGotWeapon( this, pItem );
				pItem->CheckRespawn();

				// ugly hack to update clip w/o an update clip message
				pInsert->UpdateItemInfo();
				if( m_pActiveItem )
					m_pActiveItem->UpdateItemInfo();

				pItem->Kill();
			}
			else if( gEvilImpulse101 )
			{
				// FIXME: remove anyway for deathmatch testing
				pItem->Kill();
			}
			return FALSE;
		}
		pInsert = pInsert->m_pNext;
	}

	if( pItem->AddToPlayer( this ) )
	{
		g_pGameRules->PlayerGotWeapon( this, pItem );
		pItem->CheckRespawn();

		pItem->m_pNext = m_rgpPlayerItems[pItem->iItemSlot()];
		m_rgpPlayerItems[pItem->iItemSlot()] = pItem;

		// should we switch to this item?
		if( g_pGameRules->FShouldSwitchWeapon( this, pItem ) )
		{
			SwitchWeapon( pItem );
		}

		return TRUE;
	}
	else if( gEvilImpulse101 )
	{
		// FIXME: remove anyway for deathmatch testing
		pItem->Kill();
	}
	return FALSE;
}

int CBasePlayer::RemovePlayerItem( CBasePlayerItem *pItem, bool bCallHolster )
{
	pItem->pev->nextthink = 0;// crowbar may be trying to swing again, etc.
	pItem->SetThink( NULL );

	if( m_pActiveItem == pItem )
	{
		ResetAutoaim();
		if( bCallHolster )
			pItem->Holster();
		m_pActiveItem = NULL;
		pev->viewmodel = 0;
		pev->weaponmodel = 0;
	}

	// In some cases an item can be both the active and last item, like for instance dropping all weapons and only having an exhaustible weapon left. - Solokiller
	if( m_pLastItem == pItem )
		m_pLastItem = NULL;

	CBasePlayerItem *pPrev = m_rgpPlayerItems[pItem->iItemSlot()];

	if( pPrev == pItem )
	{
		m_rgpPlayerItems[pItem->iItemSlot()] = pItem->m_pNext;
		return TRUE;
	}
	else
	{
		while( pPrev && pPrev->m_pNext != pItem )
		{
			pPrev = pPrev->m_pNext;
		}
		if( pPrev )
		{
			pPrev->m_pNext = pItem->m_pNext;
			return TRUE;
		}
	}
	return FALSE;
}

//
// Returns the unique ID for the ammo, or -1 if error
//
int CBasePlayer::GiveAmmo( int iCount, const char *szName, int iMax )
{
	if( !szName )
	{
		// no ammo.
		return -1;
	}

	if( !g_pGameRules->CanHaveAmmo( this, szName, iMax ) )
	{
		// game rules say I can't have any more of this ammo type.
		return -1;
	}

	int i = 0;

	i = GetAmmoIndex( szName );

	if( i < 0 || i >= MAX_AMMO_SLOTS )
		return -1;

	int iAdd = Q_min( iCount, iMax - m_rgAmmo[i] );
	if( iAdd < 1 )
		return i;

	m_rgAmmo[i] += iAdd;

	if( gmsgAmmoPickup )  // make sure the ammo messages have been linked first
	{
		// Send the message that ammo has been picked up
		MESSAGE_BEGIN( MSG_ONE, gmsgAmmoPickup, NULL, pev );
			WRITE_BYTE( GetAmmoIndex( szName ) );		// ammo ID
			WRITE_BYTE( iAdd );		// amount
		MESSAGE_END();
	}

	TabulateAmmo();

	return i;
}

/*
============
ItemPreFrame

Called every frame by the player PreThink
============
*/
void CBasePlayer::ItemPreFrame()
{  if( g_bContraActive[ PendingSwitchSlot( this ) ] )
		return;
#if CLIENT_WEAPONS
	if( m_flNextAttack > 0 )
#else
	if( gpGlobals->time < m_flNextAttack )
#endif
	{
		return;
	}

	if( !m_pActiveItem )
		return;

	m_pActiveItem->ItemPreFrame();
}

/*
============
ItemPostFrame

Called every frame by the player PostThink
============
*/
void CBasePlayer::ItemPostFrame()
{   if( g_bContraActive[ PendingSwitchSlot( this ) ] )
		return;
	int iPend = PendingSwitchSlot( this );
	if ( g_pPendingSwitchItem[iPend] && gpGlobals->time >= g_flPendingSwitchTime[iPend] )
	{
		CBasePlayerItem *pNextWeapon = g_pPendingSwitchItem[iPend];
		ClearPendingSwitch( this );

		if ( pev->deadflag == DEAD_NO && PlayerOwnsItem( this, pNextWeapon ) && pNextWeapon->CanDeploy() )
		{
			pev->viewmodel = 0;
			pev->weaponmodel = 0;

			m_pLastItem = m_pActiveItem;
			m_pActiveItem = pNextWeapon;

			m_pActiveItem->pev->oldbuttons = 1;
			m_pActiveItem->Deploy();
			m_pActiveItem->pev->oldbuttons = 1;
			m_pActiveItem->Deploy();
			m_pActiveItem->pev->oldbuttons = 0;

			MESSAGE_BEGIN( MSG_ONE, SVC_WEAPONANIM, NULL, pev );
				WRITE_BYTE( pev->weaponanim );
				WRITE_BYTE( m_pActiveItem->pev->body );
			MESSAGE_END();
		}
		return;
	}
	else if ( g_pPendingSwitchItem[iPend] )
	{
		return;
	}
	//static int fInSelect = FALSE;

	Player_UpdateSilencer( this );

	// check if the player is using a tank
	if( m_pTank != 0 )
		return;

#if CLIENT_WEAPONS
	if( m_flNextAttack > 0 )
#else
	if( gpGlobals->time < m_flNextAttack )
#endif
	{
		return;
	}

	ImpulseCommands();

	if( !m_pActiveItem )
		return;

	m_pActiveItem->ItemPostFrame();
}

int CBasePlayer::AmmoInventory( int iAmmoIndex )
{
	if( iAmmoIndex == -1 )
	{
		return -1;
	}

	return m_rgAmmo[iAmmoIndex];
}

int CBasePlayer::GetAmmoIndex( const char *psz )
{
	int i;

	if( !psz )
		return -1;

	for( i = 1; i < MAX_AMMO_SLOTS; i++ )
	{
		if( !CBasePlayerItem::AmmoInfoArray[i].pszName )
			continue;

		if( stricmp( psz, CBasePlayerItem::AmmoInfoArray[i].pszName ) == 0 )
			return i;
	}

	return -1;
}

// Called from UpdateClientData
// makes sure the client has all the necessary ammo info,  if values have changed
void CBasePlayer::SendAmmoUpdate( void )
{
	for( int i = 0; i < MAX_AMMO_SLOTS; i++ )
	{
		if( m_rgAmmo[i] != m_rgAmmoLast[i] )
		{
			m_rgAmmoLast[i] = m_rgAmmo[i];

			ASSERT( m_rgAmmo[i] >= 0 );
			ASSERT( m_rgAmmo[i] < 255 );

			// send "Ammo" update message
			MESSAGE_BEGIN( MSG_ONE, gmsgAmmoX, NULL, pev );
				WRITE_BYTE( i );
				WRITE_BYTE( Q_max( Q_min( m_rgAmmo[i], 254 ), 0 ) );  // clamp the value to one byte
			MESSAGE_END();
		}
	}
}

/*
=========================================================
	UpdateClientData

resends any changed player HUD info to the client.
Called every frame by PlayerPreThink
Also called at start of demo recording and playback by
ForceClientDllUpdate to ensure the demo gets messages
reflecting all of the HUD state info.
=========================================================
*/
void CBasePlayer::UpdateClientData( void )
{
	if( m_fInitHUD )
	{
		m_fInitHUD = FALSE;
		gInitHUD = FALSE;

		MESSAGE_BEGIN( MSG_ONE, gmsgResetHUD, NULL, pev );
			WRITE_BYTE( 0 );
		MESSAGE_END();

		if( !m_fGameHUDInitialized )
		{
			MESSAGE_BEGIN( MSG_ONE, gmsgInitHUD, NULL, pev );
			MESSAGE_END();

			g_pGameRules->InitHUD( this );
			m_fGameHUDInitialized = TRUE;

			m_iObserverLastMode = OBS_ROAMING;

			if( g_pGameRules->IsMultiplayer() )
			{
				FireTargets( "game_playerjoin", this, this, USE_TOGGLE, 0 );
			}
		}

		FireTargets( "game_playerspawn", this, this, USE_TOGGLE, 0 );

		// Send flashlight status
		MESSAGE_BEGIN( MSG_ONE, gmsgFlashlight, NULL, pev );
			WRITE_BYTE( FlashlightIsOn() ? 1 : 0 );
			WRITE_BYTE( m_iFlashBattery );
		MESSAGE_END();

		// Vit_amiN: the geiger state could run out of sync, too
		MESSAGE_BEGIN( MSG_ONE, gmsgGeigerRange, NULL, pev );
			WRITE_BYTE( 0 );
		MESSAGE_END();

		InitStatusBar();
	}

	if( m_iHideHUD != m_iClientHideHUD )
	{
		MESSAGE_BEGIN( MSG_ONE, gmsgHideWeapon, NULL, pev );
			WRITE_BYTE( m_iHideHUD );
		MESSAGE_END();

		m_iClientHideHUD = m_iHideHUD;
	}

	if( m_iFOV != m_iClientFOV )
	{
		MESSAGE_BEGIN( MSG_ONE, gmsgSetFOV, NULL, pev );
			WRITE_BYTE( m_iFOV );
		MESSAGE_END();

		// cache FOV change at end of function, so weapon updates can see that FOV has changed
	}

	// HACKHACK -- send the message to display the game title
	if( gDisplayTitle )
	{
		MESSAGE_BEGIN( MSG_ONE, gmsgShowGameTitle, NULL, pev );
		WRITE_BYTE( 0 );
		MESSAGE_END();
		gDisplayTitle = 0;
	}

	if( pev->health != m_iClientHealth )
	{
#define clamp( val, min, max ) ( ((val) > (max)) ? (max) : ( ((val) < (min)) ? (min) : (val) ) )
		int iHealth = clamp( pev->health, 0, 255 ); // make sure that no negative health values are sent
		if( pev->health > 0.0f && pev->health <= 1.0f )
			iHealth = 1;

		// send "health" update message
		MESSAGE_BEGIN( MSG_ONE, gmsgHealth, NULL, pev );
			WRITE_BYTE( iHealth );
		MESSAGE_END();

		m_iClientHealth = (int)pev->health;
	}

	if( (int)pev->armorvalue != m_iClientBattery )
	{
		m_iClientBattery = (int)pev->armorvalue;

		ASSERT( gmsgBattery > 0 );

		// send "health" update message
		MESSAGE_BEGIN( MSG_ONE, gmsgBattery, NULL, pev );
			WRITE_SHORT( (int)pev->armorvalue );
		MESSAGE_END();
	}

	if( pev->dmg_take || pev->dmg_save || m_bitsHUDDamage != m_bitsDamageType )
	{
		// Comes from inside me if not set
		Vector damageOrigin = pev->origin;
		// send "damage" message
		// causes screen to flash, and pain compass to show direction of damage
		edict_t *other = pev->dmg_inflictor;
		if( other )
		{
			CBaseEntity *pEntity = CBaseEntity::Instance( other );
			if( pEntity )
				damageOrigin = pEntity->Center();
		}

		// only send down damage type that have hud art
		int visibleDamageBits = m_bitsDamageType & DMG_SHOWNHUD;

		MESSAGE_BEGIN( MSG_ONE, gmsgDamage, NULL, pev );
			WRITE_BYTE( (int)pev->dmg_save );
			WRITE_BYTE( (int)pev->dmg_take );
			WRITE_LONG( visibleDamageBits );
			WRITE_COORD( damageOrigin.x );
			WRITE_COORD( damageOrigin.y );
			WRITE_COORD( damageOrigin.z );
		MESSAGE_END();

		pev->dmg_take = 0;
		pev->dmg_save = 0;
		m_bitsHUDDamage = m_bitsDamageType;

		// Clear off non-time-based damage indicators
		m_bitsDamageType &= DMG_TIMEBASED;
	}

	// Update Flashlight
	if( ( m_flFlashLightTime ) && ( m_flFlashLightTime <= gpGlobals->time ) )
	{
		if( FlashlightIsOn() )
		{
			if( m_iFlashBattery )
			{
				m_flFlashLightTime = FLASH_DRAIN_TIME + gpGlobals->time;
				m_iFlashBattery--;

				if( !m_iFlashBattery )
					FlashlightTurnOff();
			}
		}
		else
		{
			if( m_iFlashBattery < 100 )
			{
				m_flFlashLightTime = FLASH_CHARGE_TIME + gpGlobals->time;
				m_iFlashBattery++;
			}
			else
				m_flFlashLightTime = 0;
		}

		MESSAGE_BEGIN( MSG_ONE, gmsgFlashBattery, NULL, pev );
			WRITE_BYTE( m_iFlashBattery );
		MESSAGE_END();
	}

	if( m_iTrain & TRAIN_NEW )
	{
		ASSERT( gmsgTrain > 0 );

		// send "health" update message
		MESSAGE_BEGIN( MSG_ONE, gmsgTrain, NULL, pev );
			WRITE_BYTE( m_iTrain & 0xF );
		MESSAGE_END();

		m_iTrain &= ~TRAIN_NEW;
	}

	//
	// New Weapon?
	//
	if( !m_fKnownItem )
	{
		m_fKnownItem = TRUE;

	// WeaponInit Message
	// byte  = # of weapons
	//
	// for each weapon:
	// byte		name str length (not including null)
	// bytes... name
	// byte		Ammo Type
	// byte		Ammo2 Type
	// byte		bucket
	// byte		bucket pos
	// byte		flags
	// ????		Icons

		// Send ALL the weapon info now
		int i;

		for( i = 0; i < MAX_WEAPONS; i++ )
		{
			ItemInfo& II = CBasePlayerItem::ItemInfoArray[i];

			if( !II.iId )
				continue;

			const char *pszName;
			if( !II.pszName )
				pszName = "Empty";
			else
				pszName = II.pszName;

			MESSAGE_BEGIN( MSG_ONE, gmsgWeaponList, NULL, pev );  
				WRITE_STRING( pszName );			// string	weapon name
				WRITE_BYTE( GetAmmoIndex( II.pszAmmo1 ) );	// byte		Ammo Type
				WRITE_BYTE( II.iMaxAmmo1 );				// byte     Max Ammo 1
				WRITE_BYTE( GetAmmoIndex( II.pszAmmo2 ) );	// byte		Ammo2 Type
				WRITE_BYTE( II.iMaxAmmo2 );				// byte     Max Ammo 2
				WRITE_BYTE( II.iSlot );					// byte		bucket
				WRITE_BYTE( II.iPosition );				// byte		bucket pos
				WRITE_BYTE( II.iId );						// byte		id (bit index into pev->weapons)
				WRITE_BYTE( II.iFlags );					// byte		Flags
			MESSAGE_END();
		}
	}

	SendAmmoUpdate();

	// Update all the items
	for( int i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		if( m_rgpPlayerItems[i] )  // each item updates it's successors
			m_rgpPlayerItems[i]->UpdateClientData( this );
	}

	// Cache and client weapon change
	m_pClientActiveItem = m_pActiveItem;
	m_iClientFOV = m_iFOV;

	// Update Status Bar
	if( m_flNextSBarUpdateTime < gpGlobals->time )
	{
		UpdateStatusBar();
		m_flNextSBarUpdateTime = gpGlobals->time + 0.2f;
	}
}

//=========================================================
// FBecomeProne - Overridden for the player to set the proper
// physics flags when a barnacle grabs player.
//=========================================================
BOOL CBasePlayer::FBecomeProne( void )
{
	m_afPhysicsFlags |= PFLAG_ONBARNACLE;
	return TRUE;
}

//=========================================================
// BarnacleVictimBitten - bad name for a function that is called
// by Barnacle victims when the barnacle pulls their head
// into its mouth. For the player, just die.
//=========================================================
void CBasePlayer::BarnacleVictimBitten( entvars_t *pevBarnacle )
{
	TakeDamage( pevBarnacle, pevBarnacle, pev->health + pev->armorvalue, DMG_SLASH | DMG_ALWAYSGIB );
}

//=========================================================
// BarnacleVictimReleased - overridden for player who has
// physics flags concerns. 
//=========================================================
void CBasePlayer::BarnacleVictimReleased( void )
{
	m_afPhysicsFlags &= ~PFLAG_ONBARNACLE;
}

//=========================================================
// Illumination 
// return player light level plus virtual muzzle flash
//=========================================================
int CBasePlayer::Illumination( void )
{
	int iIllum = CBaseEntity::Illumination();

	iIllum += m_iWeaponFlash;
	if( iIllum > 255 )
		return 255;
	return iIllum;
}

void CBasePlayer::SetPrefsFromUserinfo( char *infobuffer )
{
	const char *pszKeyVal;

	pszKeyVal = g_engfuncs.pfnInfoKeyValue( infobuffer, "cl_autowepswitch" );

	if( pszKeyVal[0] != '\0' )
		m_iAutoWepSwitch = atoi( pszKeyVal );
	else
		m_iAutoWepSwitch = 1;
}

void CBasePlayer::EnableControl( BOOL fControl )
{
	if( !fControl )
		pev->flags |= FL_FROZEN;
	else
		pev->flags &= ~FL_FROZEN;
}

#define DOT_1DEGREE   0.9998476951564
#define DOT_2DEGREE   0.9993908270191
#define DOT_3DEGREE   0.9986295347546
#define DOT_4DEGREE   0.9975640502598
#define DOT_5DEGREE   0.9961946980917
#define DOT_6DEGREE   0.9945218953683
#define DOT_7DEGREE   0.9925461516413
#define DOT_8DEGREE   0.9902680687416
#define DOT_9DEGREE   0.9876883405951
#define DOT_10DEGREE  0.9848077530122
#define DOT_15DEGREE  0.9659258262891
#define DOT_20DEGREE  0.9396926207859
#define DOT_25DEGREE  0.9063077870367

//=========================================================
// Autoaim
// set crosshair position to point to enemey
//=========================================================
Vector CBasePlayer::GetAutoaimVector( float flDelta )
{
	if( g_iSkillLevel == SKILL_HARD )
	{
		UTIL_MakeVectors( pev->v_angle + pev->punchangle );
		return gpGlobals->v_forward;
	}

	Vector vecSrc = GetGunPosition();
	float flDist = 8192.0f;

	// always use non-sticky autoaim
	// UNDONE: use sever variable to chose!
	if( 1 || g_iSkillLevel == SKILL_MEDIUM )
	{
		m_vecAutoAim = Vector( 0, 0, 0 );
		// flDelta *= 0.5;
	}

	BOOL m_fOldTargeting = m_fOnTarget;
	Vector angles = AutoaimDeflection(vecSrc, flDist, flDelta );

	// update ontarget if changed
	if( !g_pGameRules->AllowAutoTargetCrosshair() )
		m_fOnTarget = 0;
	else if( m_fOldTargeting != m_fOnTarget )
	{
		m_pActiveItem->UpdateItemInfo();
	}

	if( angles.x > 180 )
		angles.x -= 360;
	if( angles.x < -180 )
		angles.x += 360;
	if( angles.y > 180 )
		angles.y -= 360;
	if( angles.y < -180 )
		angles.y += 360;

	if( angles.x > 25 )
		angles.x = 25;
	if( angles.x < -25 )
		angles.x = -25;
	if( angles.y > 12 )
		angles.y = 12;
	if( angles.y < -12 )
		angles.y = -12;

	// always use non-sticky autoaim
	// UNDONE: use sever variable to chose!
	if( 0 || g_iSkillLevel == SKILL_EASY )
	{
		m_vecAutoAim = m_vecAutoAim * 0.67f + angles * 0.33f;
	}
	else
	{
		m_vecAutoAim = angles * 0.9f;
	}

	// m_vecAutoAim = m_vecAutoAim * 0.99;

	// Don't send across network if sv_aim is 0
	if( g_psv_aim->value && g_psv_allow_autoaim && g_psv_allow_autoaim->value )
	{
		if( m_vecAutoAim.x != m_lastx || m_vecAutoAim.y != m_lasty )
		{
			SET_CROSSHAIRANGLE( edict(), -m_vecAutoAim.x, m_vecAutoAim.y );

			m_lastx = (int)m_vecAutoAim.x;
			m_lasty = (int)m_vecAutoAim.y;
		}
	}

	// ALERT( at_console, "%f %f\n", angles.x, angles.y );

	UTIL_MakeVectors( pev->v_angle + pev->punchangle + m_vecAutoAim );
	return gpGlobals->v_forward;
}

Vector CBasePlayer::AutoaimDeflection( Vector &vecSrc, float flDist, float flDelta )
{
	edict_t *pEdict = g_engfuncs.pfnPEntityOfEntIndex( 1 );
	CBaseEntity *pEntity;
	float bestdot;
	Vector bestdir;
	edict_t *bestent;
	TraceResult tr;

	if( !( g_psv_aim->value && g_psv_allow_autoaim && g_psv_allow_autoaim->value ))
	{
		m_fOnTarget = FALSE;
		return g_vecZero;
	}

	UTIL_MakeVectors( pev->v_angle + pev->punchangle + m_vecAutoAim );

	// try all possible entities
	bestdir = gpGlobals->v_forward;
	bestdot = flDelta; // +- 10 degrees
	bestent = NULL;

	m_fOnTarget = FALSE;

	UTIL_TraceLine( vecSrc, vecSrc + bestdir * flDist, dont_ignore_monsters, edict(), &tr );

	if( tr.pHit && tr.pHit->v.takedamage != DAMAGE_NO )
	{
		// don't look through water
		if( !( ( pev->waterlevel != 3 && tr.pHit->v.waterlevel == 3 ) || ( pev->waterlevel == 3 && tr.pHit->v.waterlevel == 0 ) ) )
		{
			if( tr.pHit->v.takedamage == DAMAGE_AIM )
				m_fOnTarget = TRUE;

			return m_vecAutoAim;
		}
	}

	for( int i = 1; i < gpGlobals->maxEntities; i++, pEdict++ )
	{
		Vector center;
		Vector dir;
		float dot;

		if( pEdict->free )	// Not in use
			continue;

		if( pEdict->v.takedamage != DAMAGE_AIM )
			continue;
		if( pEdict == edict() )
			continue;
		//if( pev->team > 0 && pEdict->v.team == pev->team )
		//	continue;	// don't aim at teammate
		if( !g_pGameRules->ShouldAutoAim( this, pEdict ) )
			continue;

		pEntity = Instance( pEdict );
		if( pEntity == NULL )
			continue;

		if( !pEntity->IsAlive() )
			continue;

		// don't look through water
		if( ( pev->waterlevel != 3 && pEntity->pev->waterlevel == 3 ) || ( pev->waterlevel == 3 && pEntity->pev->waterlevel == 0 ) )
			continue;

		center = pEntity->BodyTarget( vecSrc );

		dir = ( center - vecSrc ).Normalize();

		// make sure it's in front of the player
		if( DotProduct( dir, gpGlobals->v_forward ) < 0 )
			continue;

		dot = fabs( DotProduct( dir, gpGlobals->v_right ) ) + fabs( DotProduct( dir, gpGlobals->v_up ) ) * 0.5f;

		// tweek for distance
		dot *= 1.0f + 0.2f * ( ( center - vecSrc ).Length() / flDist );

		if( dot > bestdot )
			continue;	// to far to turn

		UTIL_TraceLine( vecSrc, center, dont_ignore_monsters, edict(), &tr );
		if( tr.flFraction != 1.0f && tr.pHit != pEdict )
		{
			// ALERT( at_console, "hit %s, can't see %s\n", STRING( tr.pHit->v.classname ), STRING( pEdict->v.classname ) );
			continue;
		}

		// don't shoot at friends
		if( IRelationship( pEntity ) < 0 )
		{
			if( !pEntity->IsPlayer() && !g_pGameRules->IsDeathmatch() )
				// ALERT( at_console, "friend\n" );
				continue;
		}

		// can shoot at this one
		bestdot = dot;
		bestent = pEdict;
		bestdir = dir;
	}

	if( bestent )
	{
		bestdir = UTIL_VecToAngles( bestdir );
		bestdir.x = -bestdir.x;
		bestdir = bestdir - pev->v_angle - pev->punchangle;

		if( bestent->v.takedamage == DAMAGE_AIM )
			m_fOnTarget = TRUE;

		return bestdir;
	}

	return Vector( 0, 0, 0 );
}

void CBasePlayer::ResetAutoaim()
{
	if( m_vecAutoAim.x != 0 || m_vecAutoAim.y != 0 )
	{
		m_vecAutoAim = Vector( 0, 0, 0 );
		SET_CROSSHAIRANGLE( edict(), 0, 0 );
	}
	m_fOnTarget = FALSE;
}

/*
=============
SetCustomDecalFrames

  UNDONE:  Determine real frame limit, 8 is a placeholder.
  Note:  -1 means no custom frames present.
=============
*/
void CBasePlayer::SetCustomDecalFrames( int nFrames )
{
	if( nFrames > 0 && nFrames < 8 )
		m_nCustomSprayFrames = nFrames;
	else
		m_nCustomSprayFrames = -1;
}

/*
=============
GetCustomDecalFrames

  Returns the # of custom frames this player's custom clan logo contains.
=============
*/
int CBasePlayer::GetCustomDecalFrames( void )
{
	return m_nCustomSprayFrames;
}

//=========================================================
// DropPlayerItem - drop the named item, or if no name,
// the active item. 
//=========================================================
void CBasePlayer::DropPlayerItem( char *pszItemName )
{
	if( !g_pGameRules->IsMultiplayer() || ( weaponstay.value > 0 ) )
	{
		// no dropping in single player.
		return;
	}

	if( pszItemName[0] == '\0' )
	{
		// if this string has no length, the client didn't type a name!
		// assume player wants to drop the active item.
		// make the string null to make future operations in this function easier
		pszItemName = NULL;
	} 

	CBasePlayerItem *pWeapon;
	int i;

	for( i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		pWeapon = m_rgpPlayerItems[i];

		while( pWeapon )
		{
			if( pszItemName )
			{
				// try to match by name. 
				if( !strcmp( pszItemName, STRING( pWeapon->pev->classname ) ) )
				{
					// match! 
					break;
				}
			}
			else
			{
				// trying to drop active item
				if( pWeapon == m_pActiveItem )
				{
					// active item!
					break;
				}
			}

			pWeapon = pWeapon->m_pNext; 
		}

		// if we land here with a valid pWeapon pointer, that's because we found the 
		// item we want to drop and hit a BREAK;  pWeapon is the item.
		if( pWeapon )
		{
			if( !g_pGameRules->GetNextBestWeapon( this, pWeapon ) )
				return; // can't drop the item they asked for, may be our last item or something we can't holster

			UTIL_MakeVectors( pev->angles ); 

			pev->weapons &= ~( 1 << pWeapon->m_iId );// take item off hud

			CWeaponBox *pWeaponBox = (CWeaponBox *)CBaseEntity::Create( "weaponbox", pev->origin + gpGlobals->v_forward * 10, pev->angles, edict() );
			pWeaponBox->pev->angles.x = 0;
			pWeaponBox->pev->angles.z = 0;
			pWeaponBox->PackWeapon( pWeapon );
			pWeaponBox->pev->velocity = gpGlobals->v_forward * 300 + gpGlobals->v_forward * 100;
			
			// drop half of the ammo for this weapon.
			int iAmmoIndex;

			iAmmoIndex = GetAmmoIndex( pWeapon->pszAmmo1() ); // ???

			if( iAmmoIndex != -1 )
			{
				// this weapon weapon uses ammo, so pack an appropriate amount.
				if( pWeapon->iFlags() & ITEM_FLAG_EXHAUSTIBLE )
				{
					// pack up all the ammo, this weapon is its own ammo type
					pWeaponBox->PackAmmo( MAKE_STRING( pWeapon->pszAmmo1() ), m_rgAmmo[iAmmoIndex] );
					m_rgAmmo[iAmmoIndex] = 0; 
				}
				else
				{
					// pack half of the ammo
					pWeaponBox->PackAmmo( MAKE_STRING( pWeapon->pszAmmo1() ), m_rgAmmo[iAmmoIndex] / 2 );
					m_rgAmmo[iAmmoIndex] /= 2; 
				}
			}

			return;// we're done, so stop searching with the FOR loop.
		}
	}
}

//=========================================================
// HasPlayerItem Does the player already have this item?
//=========================================================
BOOL CBasePlayer::HasPlayerItem( CBasePlayerItem *pCheckItem )
{
	CBasePlayerItem *pItem = m_rgpPlayerItems[pCheckItem->iItemSlot()];

	while( pItem )
	{
		if( FClassnameIs( pItem->pev, STRING( pCheckItem->pev->classname ) ) )
		{
			return TRUE;
		}
		pItem = pItem->m_pNext;
	}

	return FALSE;
}

//=========================================================
// HasNamedPlayerItem Does the player already have this item?
//=========================================================
BOOL CBasePlayer::HasNamedPlayerItem( const char *pszItemName )
{
	CBasePlayerItem *pItem;
	int i;

	for( i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		pItem = m_rgpPlayerItems[i];

		while( pItem )
		{
			if( !strcmp( pszItemName, STRING( pItem->pev->classname ) ) )
			{
				return TRUE;
			}
			pItem = pItem->m_pNext;
		}
	}

	return FALSE;
}

//=========================================================
// HasPlayerItemFromID
//=========================================================
BOOL CBasePlayer::HasPlayerItemFromID( int nID )
{
	CBasePlayerItem *pItem;
	int i;

	for( i = 0; i < MAX_ITEM_TYPES; i++ )
	{
		pItem = m_rgpPlayerItems[i];

		while( pItem )
		{
			if( nID == pItem->m_iId )
			{
				return TRUE;
			}
			pItem = pItem->m_pNext;
		}
	}

	return FALSE;
}

//=========================================================
// 
//=========================================================
BOOL CBasePlayer::SwitchWeapon( CBasePlayerItem *pWeapon ) 
{
	ClearPendingSwitch( this );
	if( !pWeapon->CanDeploy() )
	{
		return FALSE;
	}
	
	ResetAutoaim();

	if( m_pActiveItem )
	{
		m_pActiveItem->Holster();
	}

	m_pActiveItem = pWeapon;

	pWeapon->pev->oldbuttons = 1;
	pWeapon->Deploy();
	pWeapon->pev->oldbuttons = 0;

	return TRUE;
}

//=========================================================
// Dead HEV suit prop
//=========================================================
class CDeadHEV : public CBaseMonster
{
public:
	void Spawn( void );
	int Classify( void )
	{
		return CLASS_HUMAN_MILITARY;
	}

	void KeyValue( KeyValueData *pkvd );

	int m_iPose;// which sequence to display	-- temporary, don't need to save
	static const char *m_szPoses[4];
};

const char *CDeadHEV::m_szPoses[] =
{
	"deadback",
	"deadsitting",
	"deadstomach",
	"deadtable"
};

void CDeadHEV::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "pose" ) )
	{
		m_iPose = atoi( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else
		CBaseMonster::KeyValue( pkvd );
}

LINK_ENTITY_TO_CLASS( monster_hevsuit_dead, CDeadHEV )

//=========================================================
// ********** DeadHEV SPAWN **********
//=========================================================
void CDeadHEV::Spawn( void )
{
	PRECACHE_MODEL( "models/player.mdl" );
	PRECACHE_MODEL( "models/player_legs.mdl" );
	SET_MODEL( ENT( pev ), "models/player.mdl" );

	pev->effects = 0;
	pev->yaw_speed = 8;
	pev->sequence = 0;
	pev->body = 1;
	m_bloodColor = BLOOD_COLOR_RED;

	pev->sequence = LookupSequence( m_szPoses[m_iPose] );

	if( pev->sequence == -1 )
	{
		ALERT( at_console, "Dead hevsuit with bad pose\n" );
		pev->sequence = 0;
		pev->effects = EF_BRIGHTFIELD;
	}

	// Corpses have less health
	pev->health = 8;

	MonsterInitDead();
}

class CStripWeapons : public CPointEntity
{
public:
	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value );

private:
};

LINK_ENTITY_TO_CLASS( player_weaponstrip, CStripWeapons )

void CStripWeapons::Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value )
{
	CBasePlayer *pPlayer = NULL;

	if( pActivator && pActivator->IsPlayer() )
	{
		pPlayer = (CBasePlayer *)pActivator;
	}
	else if( !g_pGameRules->IsDeathmatch() )
	{
		pPlayer = (CBasePlayer *)CBaseEntity::Instance( g_engfuncs.pfnPEntityOfEntIndex( 1 ) );
	}

	if( pPlayer )
		pPlayer->RemoveAllItems( FALSE );
}

class CRevertSaved : public CPointEntity
{
public:
	void Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value );
	void EXPORT MessageThink( void );
	void EXPORT LoadThink( void );
	void KeyValue( KeyValueData *pkvd );

	virtual int Save( CSave &save );
	virtual int Restore( CRestore &restore );
	static TYPEDESCRIPTION m_SaveData[];

	inline float Duration( void ) { return pev->dmg_take; }
	inline float HoldTime( void ) { return pev->dmg_save; }
	inline float MessageTime( void ) { return m_messageTime; }
	inline float LoadTime( void ) { return m_loadTime; }

	inline void SetDuration( float duration ) { pev->dmg_take = duration; }
	inline void SetHoldTime( float hold ) { pev->dmg_save = hold; }
	inline void SetMessageTime( float time ) { m_messageTime = time; }
	inline void SetLoadTime( float time ) { m_loadTime = time; }

private:
	float m_messageTime;
	float m_loadTime;
};

LINK_ENTITY_TO_CLASS( player_loadsaved, CRevertSaved )

TYPEDESCRIPTION	CRevertSaved::m_SaveData[] =
{
	DEFINE_FIELD( CRevertSaved, m_messageTime, FIELD_FLOAT ),	// These are not actual times, but durations, so save as floats
	DEFINE_FIELD( CRevertSaved, m_loadTime, FIELD_FLOAT ),
};

IMPLEMENT_SAVERESTORE( CRevertSaved, CPointEntity )

void CRevertSaved::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "duration" ) )
	{
		SetDuration( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "holdtime" ) )
	{
		SetHoldTime( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "messagetime" ) )
	{
		SetMessageTime( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else if( FStrEq( pkvd->szKeyName, "loadtime" ) )
	{
		SetLoadTime( atof( pkvd->szValue ) );
		pkvd->fHandled = TRUE;
	}
	else
		CPointEntity::KeyValue( pkvd );
}

void CRevertSaved::Use( CBaseEntity *pActivator, CBaseEntity *pCaller, USE_TYPE useType, float value )
{
	UTIL_ScreenFadeAll( pev->rendercolor, Duration(), HoldTime(), (int)pev->renderamt, FFADE_OUT );
	pev->nextthink = gpGlobals->time + MessageTime();
	SetThink( &CRevertSaved::MessageThink );
}

void CRevertSaved::MessageThink( void )
{
	UTIL_ShowMessageAll( STRING( pev->message ) );
	float nextThink = LoadTime() - MessageTime();
	if( nextThink > 0 ) 
	{
		pev->nextthink = gpGlobals->time + nextThink;
		SetThink( &CRevertSaved::LoadThink );
	}
	else
		LoadThink();
}

void CRevertSaved::LoadThink( void )
{
	if( !gpGlobals->deathmatch )
	{
		SERVER_COMMAND( "reload\n" );
	}
}

//=========================================================
// Multiplayer intermission spots.
//=========================================================
class CInfoIntermission:public CPointEntity
{
	void Spawn( void );
	void Think( void );
};

void CInfoIntermission::Spawn( void )
{
	UTIL_SetOrigin( pev, pev->origin );
	pev->solid = SOLID_NOT;
	pev->effects = EF_NODRAW;
	pev->v_angle = g_vecZero;

	pev->nextthink = gpGlobals->time + 2.0f;// let targets spawn!
}

void CInfoIntermission::Think( void )
{
	edict_t *pTarget;

	// find my target
	pTarget = FIND_ENTITY_BY_TARGETNAME( NULL, STRING( pev->target ) );

	if( !FNullEnt( pTarget ) )
	{
		pev->v_angle = UTIL_VecToAngles( ( pTarget->v.origin - pev->origin ).Normalize() );
		pev->v_angle.x = -pev->v_angle.x;
	}
}

LINK_ENTITY_TO_CLASS( info_intermission, CInfoIntermission )
