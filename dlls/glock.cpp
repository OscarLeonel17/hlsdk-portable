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

#include "extdll.h"
#include "util.h"
#include "cbase.h"
#include "monsters.h"
#include "weapons.h"
#include "nodes.h"
#include "player.h"
#ifndef CLIENT_DLL
#include "skill.h"
#include "studio.h"
extern BOOL Player_IsSprinting( CBasePlayer *pPlayer );
extern BOOL Player_IsSilencerBusy( CBasePlayer *pPlayer );
#else
extern "C" int CL_IsGlockSilenced( void );
extern "C" int CL_IsGlockSilencerBusy( void );
extern "C" int CL_IsSuperSprinting( void );
extern "C" int CL_FindViewModelSequence( const char *pszName );
extern "C" float CL_GetViewModelSeqDuration( int iSeq, float flFallback );
#endif

enum glock_e
{
	GLOCK_IDLE1 = 0,
	GLOCK_IDLE2,
	GLOCK_IDLE3,
	GLOCK_SHOOT,
	GLOCK_SHOOT_EMPTY,
	GLOCK_RELOAD,
	GLOCK_RELOAD_NOT_EMPTY,
	GLOCK_DRAW,
	GLOCK_HOLSTER,
	GLOCK_ADD_SILENCER,
	GLOCK_RUN1,
	GLOCK_RUNSTART,
	GLOCK_RUNEND
};

#ifndef CLIENT_DLL
static int   g_iGlockRunState[33];
static float g_flGlockRunTime[33];
static float g_flGlockDrawEnd[33];

static int GlockSlot( CBasePlayer *pPlayer )
{
	if( !pPlayer )
		return 0;
	int i = pPlayer->entindex();
	if( i < 0 || i > 32 )
		return 0;
	return i;
}

static bool g_bGlockMdlLoaded = false;
static float g_flGlockSeqDur[32];
static int g_iGlockSeqRun1 = GLOCK_RUN1;
static int g_iGlockSeqRunStart = GLOCK_RUNSTART;
static int g_iGlockSeqRunEnd = GLOCK_RUNEND;
static int g_iGlockSeqHolster = GLOCK_HOLSTER;
static int g_iGlockSeqDraw = GLOCK_DRAW;

static void GlockEnsureModelInfo( void )
{
	if( g_bGlockMdlLoaded )
		return;
	g_bGlockMdlLoaded = true;
	for( int i = 0; i < 32; i++ )
		g_flGlockSeqDur[i] = 0.0f;

	int iLen = 0;
	byte *pFile = LOAD_FILE_FOR_ME( "models/v_9mmhandgun.mdl", &iLen );
	if( !pFile )
		return;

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
				if( pseq[i].fps > 0.0f && pseq[i].numframes > 0 )
					g_flGlockSeqDur[i] = (float)pseq[i].numframes / pseq[i].fps;

				if( !stricmp( pseq[i].label, "run1" ) )
					g_iGlockSeqRun1 = i;
				else if( !stricmp( pseq[i].label, "runstart" ) )
					g_iGlockSeqRunStart = i;
				else if( !stricmp( pseq[i].label, "runend" ) )
					g_iGlockSeqRunEnd = i;
				else if( !stricmp( pseq[i].label, "holster" ) )
					g_iGlockSeqHolster = i;
				else if( !stricmp( pseq[i].label, "draw" ) )
					g_iGlockSeqDraw = i;
			}
		}
	}
	FREE_FILE( pFile );
}

static float GlockSeqDuration( int iSeq, float flFallback )
{
	GlockEnsureModelInfo();
	if( iSeq >= 0 && iSeq < 32 && g_flGlockSeqDur[iSeq] > 0.05f )
		return g_flGlockSeqDur[iSeq];
	return flFallback;
}

static int GlockGetSeq( const char *szName, int iFallback )
{
	GlockEnsureModelInfo();
	if( !stricmp( szName, "run1" ) ) return g_iGlockSeqRun1;
	if( !stricmp( szName, "runstart" ) ) return g_iGlockSeqRunStart;
	if( !stricmp( szName, "runend" ) ) return g_iGlockSeqRunEnd;
	if( !stricmp( szName, "holster" ) ) return g_iGlockSeqHolster;
	if( !stricmp( szName, "draw" ) ) return g_iGlockSeqDraw;
	return iFallback;
}

static inline bool GlockIsSprinting( CBasePlayer *pPlayer )
{
	return Player_IsSprinting( pPlayer ) != FALSE;
}

static inline bool GlockIsSilencerBusy( CBasePlayer *pPlayer )
{
	return Player_IsSilencerBusy( pPlayer ) != FALSE;
}

static inline void GlockResetRun( CBasePlayer *pPlayer )
{
	int s = GlockSlot( pPlayer );
	g_iGlockRunState[s] = 0;
	g_flGlockRunTime[s] = 0.0f;
}
#else
static int   s_iClGlockRunState = 0;
static float s_flClGlockRunTime = 0.0f;
static float s_flClGlockDrawEnd = 0.0f;

static float GlockSeqDuration( int iSeq, float flFallback )
{
	return CL_GetViewModelSeqDuration( iSeq, flFallback );
}

static int GlockGetSeq( const char *szName, int iFallback )
{
	int s = CL_FindViewModelSequence( szName );
	return ( s >= 0 ) ? s : iFallback;
}

static inline bool GlockIsSprinting( CBasePlayer *pPlayer )
{
	return CL_IsSuperSprinting() != 0;
}

static inline bool GlockIsSilencerBusy( CBasePlayer *pPlayer )
{
	return CL_IsGlockSilencerBusy() != 0;
}

static inline void GlockResetRun( CBasePlayer *pPlayer )
{
	s_iClGlockRunState = 0;
	s_flClGlockRunTime = 0.0f;
}
#endif

static inline BOOL GlockIsSilenced( CBasePlayerWeapon *pWeap )
{
#ifdef CLIENT_DLL
	return CL_IsGlockSilenced() ? TRUE : FALSE;
#else
	return ( pWeap && pWeap->pev->body == 1 ) ? TRUE : FALSE;
#endif
}

LINK_ENTITY_TO_CLASS( weapon_glock, CGlock )
LINK_ENTITY_TO_CLASS( weapon_9mmhandgun, CGlock )

void CGlock::Spawn()
{
	pev->classname = MAKE_STRING( "weapon_9mmhandgun" ); // hack to allow for old names
	Precache();
	m_iId = WEAPON_GLOCK;
	SET_MODEL( ENT( pev ), "models/w_9mmhandgun.mdl" );

	m_iDefaultAmmo = GLOCK_DEFAULT_GIVE;

	FallInit();// get ready to fall down.
}

void CGlock::Precache( void )
{
	PRECACHE_MODEL( "models/v_9mmhandgun.mdl" );
	PRECACHE_MODEL( "models/w_9mmhandgun.mdl" );
	PRECACHE_MODEL( "models/p_9mmhandgun.mdl" );

	m_iShell = PRECACHE_MODEL( "models/shell.mdl" );// brass shell

	PRECACHE_SOUND( "items/9mmclip1.wav" );
	PRECACHE_SOUND( "items/9mmclip2.wav" );

	PRECACHE_SOUND( "weapons/pl_gun1.wav" );//silenced handgun
	PRECACHE_SOUND( "weapons/pl_gun2.wav" );//silenced handgun
	PRECACHE_SOUND( "weapons/pl_gun3.wav" );//handgun
	PRECACHE_SOUND( "weapons/pl_addsilencer.wav" );//attach silencer

	m_usFireGlock1 = PRECACHE_EVENT( 1, "events/glock1.sc" );
	m_usFireGlock2 = PRECACHE_EVENT( 1, "events/glock2.sc" );
}

int CGlock::GetItemInfo( ItemInfo *p )
{
	p->pszName = STRING( pev->classname );
	p->pszAmmo1 = "9mm";
	p->iMaxAmmo1 = _9MM_MAX_CARRY;
	p->pszAmmo2 = NULL;
	p->iMaxAmmo2 = -1;
	p->iMaxClip = GLOCK_MAX_CLIP;
	p->iSlot = 1;
	p->iPosition = 0;
	p->iFlags = 0;
	p->iId = m_iId = WEAPON_GLOCK;
	p->iWeight = GLOCK_WEIGHT;

	return 1;
}

int CGlock::AddToPlayer( CBasePlayer *pPlayer )
{
	if( CBasePlayerWeapon::AddToPlayer( pPlayer ) )
	{
		MESSAGE_BEGIN( MSG_ONE, gmsgWeapPickup, NULL, pPlayer->pev );
			WRITE_BYTE( m_iId );
		MESSAGE_END();
		return TRUE;
	}
	return FALSE;
}

BOOL CGlock::Deploy()
{
	GlockResetRun( m_pPlayer );
	int iDraw = GlockGetSeq( "draw", GLOCK_DRAW );
	float flDrawDur = GlockSeqDuration( iDraw, 0.50f );
#ifndef CLIENT_DLL
	int s = GlockSlot( m_pPlayer );
	g_flGlockDrawEnd[s] = gpGlobals->time + flDrawDur;
	if( m_pPlayer )
		CLIENT_COMMAND( m_pPlayer->edict(), ( pev->body == 1 ) ? "_glock_silencer 1\n" : "_glock_silencer 0\n" );
#else
	s_flClGlockDrawEnd = gpGlobals->time + flDrawDur;
#endif
	BOOL bRes = DefaultDeploy( "models/v_9mmhandgun.mdl", "models/p_9mmhandgun.mdl", iDraw, "onehanded", /*UseDecrement() ? 1 : 0*/ 0, pev->body );
	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + flDrawDur + 0.1f;
	return bRes;
}

void CGlock::Holster( int skiplocal /* = 0 */ )
{
	GlockResetRun( m_pPlayer );
#ifndef CLIENT_DLL
	int s = GlockSlot( m_pPlayer );
	g_flGlockDrawEnd[s] = 0.0f;
#else
	s_flClGlockDrawEnd = 0.0f;
#endif
	int iHolster = GlockGetSeq( "holster", GLOCK_HOLSTER );
	float flHolsterDur = GlockSeqDuration( iHolster, 0.50f );
	m_pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + flHolsterDur;
	SendWeaponAnim( iHolster, skiplocal, pev->body );
}

void CGlock::SecondaryAttack( void )
{
	GlockFire( 0.1f, 0.2f, FALSE );
}

void CGlock::PrimaryAttack( void )
{
	GlockFire( 0.01f, 0.3f, TRUE );
}

void CGlock::GlockFire( float flSpread, float flCycleTime, BOOL fUseAutoAim )
{
	if( GlockIsSilencerBusy( m_pPlayer ) )
		return;

	if( m_iClip <= 0 )
	{
		if( m_fFireOnEmpty )
		{
			PlayEmptySound();
			m_flNextPrimaryAttack = GetNextAttackDelay( 0.2f );
		}

		return;
	}

	GlockResetRun( m_pPlayer );
	m_iClip--;

	BOOL bSilenced = GlockIsSilenced( this );

	if( !bSilenced )
		m_pPlayer->pev->effects = (int)( m_pPlayer->pev->effects ) | EF_MUZZLEFLASH;

	int flags;
#if CLIENT_WEAPONS
	flags = FEV_NOTHOST;
#else
	flags = 0;
#endif
	// player "shoot" animation
	m_pPlayer->SetAnimation( PLAYER_ATTACK1 );

	// silenced: enemigos no escuchan el disparo, mayor precision y leve aumento de dano
	if( bSilenced )
	{
		m_pPlayer->m_iWeaponVolume = 0;
		m_pPlayer->m_iWeaponFlash = DIM_GUN_FLASH;
		flSpread *= 0.35f;
	}
	else
	{
		// non-silenced
		m_pPlayer->m_iWeaponVolume = NORMAL_GUN_VOLUME;
		m_pPlayer->m_iWeaponFlash = NORMAL_GUN_FLASH;
	}

	Vector vecSrc = m_pPlayer->GetGunPosition();
	Vector vecAiming;

	if( fUseAutoAim )
	{
		vecAiming = m_pPlayer->GetAutoaimVector( AUTOAIM_10DEGREES );
	}
	else
	{
		vecAiming = gpGlobals->v_forward;
	}

	int iDamage = 0;
#ifndef CLIENT_DLL
	if( bSilenced )
		iDamage = (int)gSkillData.plrDmg9MM + 3;
#endif

	Vector vecDir;
	vecDir = m_pPlayer->FireBulletsPlayer( 1, vecSrc, vecAiming, Vector( flSpread, flSpread, flSpread ), 8192, BULLET_PLAYER_9MM, 0, iDamage, m_pPlayer->pev, m_pPlayer->random_seed );

	PLAYBACK_EVENT_FULL( flags, m_pPlayer->edict(), fUseAutoAim ? m_usFireGlock1 : m_usFireGlock2, 0.0, g_vecZero, g_vecZero, vecDir.x, vecDir.y, 0, 0, ( m_iClip == 0 ) ? 1 : 0, bSilenced ? 1 : 0 );

	m_flNextPrimaryAttack = m_flNextSecondaryAttack = GetNextAttackDelay( flCycleTime );

	if( !m_iClip && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 )
		// HEV suit - indicate out of ammo condition
		m_pPlayer->SetSuitUpdate( "!HEV_AMO0", FALSE, 0 );

	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.35f;
}

void CGlock::Reload( void )
{
	if( GlockIsSilencerBusy( m_pPlayer ) )
		return;

	if( m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 || m_iClip == GLOCK_MAX_CLIP )
		return;

	GlockResetRun( m_pPlayer );

	int iResult;
	int iBody = GlockIsSilenced( this ) ? 1 : 0;

	if( m_iClip == 0 )
		iResult = DefaultReload( GLOCK_MAX_CLIP, GLOCK_RELOAD, 1.5f, iBody );
	else
		iResult = DefaultReload( GLOCK_MAX_CLIP, GLOCK_RELOAD_NOT_EMPTY, 1.5f, iBody );

	if( iResult )
	{
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 1.55f;
	}
}

void CGlock::WeaponIdle( void )
{
	ResetEmptySound();

	m_pPlayer->GetAutoaimVector( AUTOAIM_10DEGREES );

	// No cortar animacion de poner/quitar silenciador
	if( GlockIsSilencerBusy( m_pPlayer ) )
		return;

	int iBody = GlockIsSilenced( this ) ? 1 : 0;

#ifndef CLIENT_DLL
	int s = GlockSlot( m_pPlayer );
	int &iRunState = g_iGlockRunState[s];
	float &flRunTime = g_flGlockRunTime[s];
	float flDrawEnd = g_flGlockDrawEnd[s];
#else
	int &iRunState = s_iClGlockRunState;
	float &flRunTime = s_flClGlockRunTime;
	float flDrawEnd = s_flClGlockDrawEnd;
#endif

	// No interrumpir el draw mientras se reproduce
	if( gpGlobals->time < flDrawEnd )
		return;

	// Animaciones de +supercorrer (runstart -> run1 -> runend) igual que crowbar.cpp
	int iRun1 = GlockGetSeq( "run1", GLOCK_RUN1 );
	int iRunStart = GlockGetSeq( "runstart", GLOCK_RUNSTART );
	int iRunEnd = GlockGetSeq( "runend", GLOCK_RUNEND );
	bool bRunningNow = ( GlockIsSprinting( m_pPlayer ) && m_pPlayer->pev->velocity.Length2D() > 180.0f );

	if( bRunningNow && iRun1 >= 0 )
	{
		if( iRunState == 0 || iRunState == 3 )
		{
			if( iRunStart >= 0 )
			{
				SendWeaponAnim( iRunStart, 1, iBody );
				iRunState = 1;
				flRunTime = gpGlobals->time + GlockSeqDuration( iRunStart, 0.35f );
			}
			else
			{
				SendWeaponAnim( iRun1, 1, iBody );
				iRunState = 2;
				flRunTime = gpGlobals->time + GlockSeqDuration( iRun1, 0.40f );
			}
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 10.0f;
		}
		else if( iRunState == 1 && gpGlobals->time >= flRunTime )
		{
			SendWeaponAnim( iRun1, 1, iBody );
			iRunState = 2;
			flRunTime = gpGlobals->time + GlockSeqDuration( iRun1, 0.40f );
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 10.0f;
		}
		return;
	}
	else
	{
		if( iRunState == 1 || iRunState == 2 )
		{
			if( iRunEnd >= 0 )
			{
				SendWeaponAnim( iRunEnd, 1, iBody );
				iRunState = 3;
				flRunTime = gpGlobals->time + GlockSeqDuration( iRunEnd, 0.35f );
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 10.0f;
				return;
			}
			iRunState = 0;
			SendWeaponAnim( GLOCK_IDLE1, 1, iBody );
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 60.0f / 16.0f;
			return;
		}
		else if( iRunState == 3 )
		{
			if( gpGlobals->time >= flRunTime )
			{
				iRunState = 0;
				SendWeaponAnim( GLOCK_IDLE1, 1, iBody );
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 60.0f / 16.0f;
			}
			return;
		}
	}

	if( m_flTimeWeaponIdle > UTIL_WeaponTimeBase() )
		return;

	// only idle if the slid isn't back
	if( m_iClip != 0 )
	{
		int iAnim;
		float flRand = UTIL_SharedRandomFloat( m_pPlayer->random_seed, 0.0, 1.0 );

		if( flRand <= 0.3f + 0 * 0.75f )
		{
			iAnim = GLOCK_IDLE3;
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 49.0f / 16.0f;
		}
		else if( flRand <= 0.6f + 0 * 0.875f )
		{
			iAnim = GLOCK_IDLE1;
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 60.0f / 16.0f;
		}
		else
		{
			iAnim = GLOCK_IDLE2;
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 40.0f / 16.0f;
		}
		SendWeaponAnim( iAnim, 1, iBody );
	}
}

class CGlockAmmo : public CBasePlayerAmmo
{
	void Spawn( void )
	{ 
		Precache();
		SET_MODEL( ENT( pev ), "models/w_9mmclip.mdl" );
		CBasePlayerAmmo::Spawn();
	}

	void Precache( void )
	{
		PRECACHE_MODEL( "models/w_9mmclip.mdl" );
		PRECACHE_SOUND( "items/9mmclip1.wav" );
	}

	BOOL AddAmmo( CBaseEntity *pOther )
	{
		if( pOther->GiveAmmo( AMMO_GLOCKCLIP_GIVE, "9mm", _9MM_MAX_CARRY ) != -1 )
		{
			EMIT_SOUND( ENT( pev ), CHAN_ITEM, "items/9mmclip1.wav", 1, ATTN_NORM );
			return TRUE;
		}
		return FALSE;
	}
};

LINK_ENTITY_TO_CLASS( ammo_glockclip, CGlockAmmo )
LINK_ENTITY_TO_CLASS( ammo_9mmclip, CGlockAmmo )