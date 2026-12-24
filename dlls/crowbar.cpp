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
#include "gamerules.h"

#if !CLIENT_DLL
#include "studio.h"
#endif

#define	CROWBAR_BODYHIT_VOLUME 128
#define	CROWBAR_WALLHIT_VOLUME 512

LINK_ENTITY_TO_CLASS( weapon_crowbar, CCrowbar )

#if CLIENT_DLL
extern "C" int CL_IsSuperSprinting( void );
extern "C" float CL_GetCrowbarSeqDuration( int iSeq, float flFallback );
#else
extern BOOL Player_IsSprinting( CBasePlayer *pPlayer );
#endif

// Servidor Y cliente (prediccion) deben decidir lo mismo.
static inline bool CrowbarNoSecondary( void )
{
#if CLIENT_DLL
	return bIsMultiplayer();
#else
	return g_pGameRules->IsMultiplayer() != 0;
#endif
}

static inline bool CrowbarIsSprinting( CBasePlayer *pPlayer )
{
#if CLIENT_DLL
	return CL_IsSuperSprinting() != 0;
#else
	return Player_IsSprinting( pPlayer ) != FALSE;
#endif
}

static float CrowbarSeqDuration( int iSeq, float flFallback )
{
#if CLIENT_DLL
	return CL_GetCrowbarSeqDuration( iSeq, flFallback );
#else
	static bool s_bLoaded = false;
	static float s_flDurations[32];

	if ( !s_bLoaded )
	{
		s_bLoaded = true;
		for ( int i = 0; i < 32; i++ )
			s_flDurations[i] = 0.0f;

		int iLen = 0;
		byte *pFile = LOAD_FILE_FOR_ME( "models/v_crowbar.mdl", &iLen );
		if ( pFile )
		{
			if ( iLen >= (int)sizeof( studiohdr_t ) )
			{
				studiohdr_t *phdr = (studiohdr_t *)pFile;
				if ( memcmp( pFile, "IDST", 4 ) == 0 && phdr->numseq > 0 && phdr->seqindex > 0 &&
				     phdr->seqindex + phdr->numseq * (int)sizeof( mstudioseqdesc_t ) <= iLen )
				{
					mstudioseqdesc_t *pseq = (mstudioseqdesc_t *)( pFile + phdr->seqindex );
					int count = ( phdr->numseq < 32 ) ? phdr->numseq : 32;
					for ( int i = 0; i < count; i++ )
					{
						if ( pseq[i].fps > 0.0f && pseq[i].numframes > 0 )
							s_flDurations[i] = (float)pseq[i].numframes / pseq[i].fps;
					}
				}
			}
			FREE_FILE( pFile );
		}
	}

	if ( iSeq >= 0 && iSeq < 32 && s_flDurations[iSeq] > 0.05f )
		return s_flDurations[iSeq];

	return flFallback;
#endif
}

// Orden exacto de secuencias en tu v_crowbar.mdl (0..18)
enum crowbar_e
{
	CROWBAR_IDLE = 0,          // 0: idle1
	CROWBAR_DRAW,              // 1: draw
	CROWBAR_HOLSTER,           // 2: holster
	CROWBAR_ATTACK1HIT,        // 3: attack1
	CROWBAR_ATTACK1MISS,       // 4: attack1miss
	CROWBAR_ATTACK2MISS,       // 5: attack2 (miss2.wav)
	CROWBAR_ATTACK2HIT,        // 6: attack2hit
	CROWBAR_ATTACK3MISS,       // 7: attack3 (miss3.wav)
	CROWBAR_ATTACK3HIT,        // 8: attack3hit
	CROWBAR_CONTRATTACK,       // 9: contrattack
	CROWBAR_SATTACKHIT,        // 10: sattackhit
	CROWBAR_SATTACKMISS,       // 11: sattackmiss
	CROWBAR_IDLE2,             // 12: idle2
	CROWBAR_SCHARGEATTACKLOOP, // 13: schargeattackloop
	CROWBAR_SATTACKCHARGE,     // 14: sattackcharge
	CROWBAR_IDLE3,             // 15: idle3
	CROWBAR_RUN1,              // 16: run1
	CROWBAR_RUNSTART,          // 17: runstart
	CROWBAR_RUNEND             // 18: runend
};

void CCrowbar::Spawn()
{
	Precache();
	m_iId = WEAPON_CROWBAR;
	SET_MODEL( ENT( pev ), "models/w_crowbar.mdl" );
	m_iClip = -1;

	FallInit();// get ready to fall down.
}

void CCrowbar::Precache( void )
{
	PRECACHE_MODEL( "models/v_crowbar.mdl" );
	PRECACHE_MODEL( "models/w_crowbar.mdl" );
	PRECACHE_MODEL( "models/p_crowbar.mdl" );
	PRECACHE_SOUND( "weapons/cbar_hit1.wav" );
	PRECACHE_SOUND( "weapons/cbar_hit2.wav" );
	PRECACHE_SOUND( "weapons/cbar_hitbod1.wav" );
	PRECACHE_SOUND( "weapons/cbar_hitbod2.wav" );
	PRECACHE_SOUND( "weapons/cbar_hitbod3.wav" );
	PRECACHE_SOUND( "weapons/cbar_miss1.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/subulawa.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/subulawa2.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/cbarkill.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/contrattack.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/canto1.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/PalancaDraw.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/Attack1.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/Attack2.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/Attack3.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/miss1.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/miss2.wav" );
	PRECACHE_SOUND( "weapons/Crowbar/miss3.wav" );

	m_usCrowbar = PRECACHE_EVENT( 1, "events/crowbar.sc" );
}

int CCrowbar::GetItemInfo( ItemInfo *p )
{
	p->pszName = STRING( pev->classname );
	p->pszAmmo1 = NULL;
	p->iMaxAmmo1 = -1;
	p->pszAmmo2 = NULL;
	p->iMaxAmmo2 = -1;
	p->iMaxClip = WEAPON_NOCLIP;
	p->iSlot = 0;
	p->iPosition = 0;
	p->iId = WEAPON_CROWBAR;
	p->iWeight = CROWBAR_WEIGHT;
	return 1;
}

int CCrowbar::AddToPlayer( CBasePlayer *pPlayer )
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

BOOL CCrowbar::Deploy()
{
	m_flChargeStart = 0;
	m_iChargeState = 0;
	m_flChargeAnimEnd = 0;
	m_iRunState = 0;
	m_flRunStateTime = 0;

	float flDrawDur = CrowbarSeqDuration( CROWBAR_DRAW, 0.5f );
	m_flAttackAnimEnd = gpGlobals->time + flDrawDur;

	BOOL bRes = DefaultDeploy( "models/v_crowbar.mdl", "models/p_crowbar.mdl", CROWBAR_DRAW, "crowbar" );
	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + flDrawDur + 0.1f;
	return bRes;
}

void CCrowbar::Holster( int skiplocal /* = 0 */ )
{
	m_flChargeStart = 0;
	m_iChargeState = 0;
	m_flChargeAnimEnd = 0;
	m_iRunState = 0;
	m_flRunStateTime = 0;
	m_flAttackAnimEnd = 0;
#if !CLIENT_DLL
	STOP_SOUND( ENT(m_pPlayer->pev), CHAN_VOICE, "weapons/Crowbar/subulawa.wav" );
#endif
	m_pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + 0.5f;
	SendWeaponAnim( CROWBAR_HOLSTER );
}

void FindHullIntersection( const Vector &vecSrc, TraceResult &tr, float *mins, float *maxs, edict_t *pEntity )
{
	int		i, j, k;
	float		distance;
	float		*minmaxs[2] = {mins, maxs};
	TraceResult	tmpTrace;
	Vector		vecHullEnd = tr.vecEndPos;
	Vector		vecEnd;

	distance = 1e6f;

	vecHullEnd = vecSrc + ( ( vecHullEnd - vecSrc ) * 2.0f );
	UTIL_TraceLine( vecSrc, vecHullEnd, dont_ignore_monsters, pEntity, &tmpTrace );
	if( tmpTrace.flFraction < 1.0f )
	{
		tr = tmpTrace;
		return;
	}

	for( i = 0; i < 2; i++ )
	{
		for( j = 0; j < 2; j++ )
		{
			for( k = 0; k < 2; k++ )
			{
				vecEnd.x = vecHullEnd.x + minmaxs[i][0];
				vecEnd.y = vecHullEnd.y + minmaxs[j][1];
				vecEnd.z = vecHullEnd.z + minmaxs[k][2];

				UTIL_TraceLine( vecSrc, vecEnd, dont_ignore_monsters, pEntity, &tmpTrace );
				if( tmpTrace.flFraction < 1.0f )
				{
					float thisDistance = ( tmpTrace.vecEndPos - vecSrc ).Length();
					if( thisDistance < distance )
					{
						tr = tmpTrace;
						distance = thisDistance;
					}
				}
			}
		}
	}
}

void CCrowbar::PrimaryAttack()
{
	if ( m_flChargeStart > 0 )
	{
		m_flChargeStart = 0;
		m_iChargeState = 0;
		m_flChargeAnimEnd = 0;
#if !CLIENT_DLL
		STOP_SOUND( ENT(m_pPlayer->pev), CHAN_VOICE, "weapons/Crowbar/subulawa.wav" );
#endif
	}

	// Si estaba corriendo con +supercorrer, interrumpe limpio para golpear
	m_iRunState = 0;
	m_flRunStateTime = 0;

	if( !Swing( 1 ) )
	{
#if !CLIENT_DLL
		SetThink( &CCrowbar::SwingAgain );
		pev->nextthink = gpGlobals->time + 0.1f;
#endif
	}
}

void CCrowbar::Smack()
{
	DecalGunshot( &m_trHit, BULLET_PLAYER_CROWBAR );
}

void CCrowbar::SwingAgain( void )
{
	Swing( 0 );
}

int CCrowbar::Swing( int fFirst )
{
	int fDidHit = FALSE;

	TraceResult tr;

	UTIL_MakeVectors( m_pPlayer->pev->v_angle );
	Vector vecSrc = m_pPlayer->GetGunPosition();
	Vector vecEnd = vecSrc + gpGlobals->v_forward * 32.0f;

	UTIL_TraceLine( vecSrc, vecEnd, dont_ignore_monsters, ENT( m_pPlayer->pev ), &tr );

#if !CLIENT_DLL
	if( tr.flFraction >= 1.0f )
	{
		UTIL_TraceHull( vecSrc, vecEnd, dont_ignore_monsters, head_hull, ENT( m_pPlayer->pev ), &tr );
		if( tr.flFraction < 1.0f )
		{
			CBaseEntity *pHit = CBaseEntity::Instance( tr.pHit );
			if( !pHit || pHit->IsBSPModel() )
				FindHullIntersection( vecSrc, tr, VEC_DUCK_HULL_MIN, VEC_DUCK_HULL_MAX, m_pPlayer->edict() );
			vecEnd = tr.vecEndPos;
		}
	}
#endif
	if( fFirst )
	{
		PLAYBACK_EVENT_FULL( FEV_NOTHOST, m_pPlayer->edict(), m_usCrowbar, 
		0.0f, g_vecZero, g_vecZero, 0, 0, 0,
		0, 0, 0 );
	}

	if( tr.flFraction >= 1.0f )
	{
		if( fFirst )
		{
			// miss
			m_iRunState = 0;
			m_flRunStateTime = 0;
			m_flNextPrimaryAttack = GetNextAttackDelay( 0.5 );
			m_flAttackAnimEnd = gpGlobals->time + 0.50f;
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.55f;
			m_pPlayer->SetAnimation( PLAYER_ATTACK1 );
		}
	}
	else
	{
		m_iRunState = 0;
		m_flRunStateTime = 0;

		switch( ( m_iSwing++ ) % 3 )
		{
		case 0:
			SendWeaponAnim( CROWBAR_ATTACK1HIT );
			break;
		case 1:
			SendWeaponAnim( CROWBAR_ATTACK2HIT );
			break;
		case 2:
			SendWeaponAnim( CROWBAR_ATTACK3HIT );
			break;
		}

		// player "shoot" animation
		m_pPlayer->SetAnimation( PLAYER_ATTACK1 );

#if !CLIENT_DLL
		// hit
		fDidHit = TRUE;
		CBaseEntity *pEntity = CBaseEntity::Instance( tr.pHit );

		float flVol = 1.0f;
		int fHitWorld = TRUE;

		if( pEntity )
		{
			ClearMultiDamage();
#if CLIENT_WEAPONS
			if( ( m_flNextPrimaryAttack + 1.0f == UTIL_WeaponTimeBase() ) || g_pGameRules->IsMultiplayer() )
#else
			if( ( m_flNextPrimaryAttack + 1.0f < UTIL_WeaponTimeBase() ) || g_pGameRules->IsMultiplayer() )
#endif
			{
				pEntity->TraceAttack( m_pPlayer->pev, gSkillData.plrDmgCrowbar, gpGlobals->v_forward, &tr, DMG_CLUB ); 
			}
			else
			{
				pEntity->TraceAttack( m_pPlayer->pev, gSkillData.plrDmgCrowbar * 0.5f, gpGlobals->v_forward, &tr, DMG_CLUB ); 
			}
			ApplyMultiDamage( m_pPlayer->pev, m_pPlayer->pev );

			if( pEntity->Classify() != CLASS_NONE && pEntity->Classify() != CLASS_MACHINE )
			{
				switch( RANDOM_LONG( 0, 2 ) )
				{
				case 0:
					EMIT_SOUND( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/cbar_hitbod1.wav", 1.0f, ATTN_NORM );
					break;
				case 1:
					EMIT_SOUND( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/cbar_hitbod2.wav", 1.0f, ATTN_NORM );
					break;
				case 2:
					EMIT_SOUND( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/cbar_hitbod3.wav", 1.0f, ATTN_NORM );
					break;
				}

				m_pPlayer->m_iWeaponVolume = CROWBAR_BODYHIT_VOLUME;

				if( !pEntity->IsAlive() )
				{
#if CROWBAR_FIX_RAPID_CROWBAR
					m_flNextPrimaryAttack = GetNextAttackDelay(0.25);
#endif
					m_flAttackAnimEnd = gpGlobals->time + 0.45f;
					m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.50f;
					return TRUE;
				}
				else
					flVol = 0.1f;

				fHitWorld = FALSE;
			}
		}

		if( fHitWorld )
		{
			float fvolbar = TEXTURETYPE_PlaySound( &tr, vecSrc, vecSrc + ( vecEnd - vecSrc ) * 2.0f, BULLET_PLAYER_CROWBAR );

			if( g_pGameRules->IsMultiplayer() )
			{
				fvolbar = 1.0f;
			}

			switch( RANDOM_LONG( 0, 1 ) )
			{
			case 0:
				EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/cbar_hit1.wav", fvolbar, ATTN_NORM, 0, 98 + RANDOM_LONG( 0, 3 ) ); 
				break;
			case 1:
				EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/cbar_hit2.wav", fvolbar, ATTN_NORM, 0, 98 + RANDOM_LONG( 0, 3 ) );
				break;
			}

			m_trHit = tr;
		}

		m_pPlayer->m_iWeaponVolume = (int)( flVol * CROWBAR_WALLHIT_VOLUME );

		SetThink( &CCrowbar::Smack );
		pev->nextthink = gpGlobals->time + 0.2f;
#endif
#if CROWBAR_DELAY_FIX
		m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + 0.25f;
#else
		m_flNextPrimaryAttack = GetNextAttackDelay( 0.25f );
#endif
		m_flAttackAnimEnd = gpGlobals->time + 0.45f;
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.50f;
	}

	return fDidHit;
}

void CCrowbar::SecondaryAttack( void )
{
	if ( CrowbarNoSecondary() )
		return;

	m_iRunState = 0;
	m_flRunStateTime = 0;
	m_flAttackAnimEnd = 0;

	if ( m_flChargeStart == 0 )
	{
		m_flChargeStart = gpGlobals->time;
		m_iChargeState = 1;
		m_flChargeAnimEnd = gpGlobals->time + CrowbarSeqDuration( CROWBAR_SATTACKCHARGE, 0.50f );
#if !CLIENT_DLL
		EMIT_SOUND( ENT(m_pPlayer->pev), CHAN_VOICE, "weapons/Crowbar/subulawa.wav", 1.0, ATTN_NORM );
#endif
		SendWeaponAnim( CROWBAR_SATTACKCHARGE );
	}
	else if ( m_iChargeState == 1 && gpGlobals->time >= m_flChargeAnimEnd )
	{
		m_iChargeState = 2;
		SendWeaponAnim( CROWBAR_SCHARGEATTACKLOOP );
	}

	m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + 0.1f;
	m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 0.05f;
	m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.02f;
}

void CCrowbar::WeaponIdle( void )
{
	// 1. Cuando sueltas el boton del ataque secundario
	if ( m_flChargeStart > 0 )
	{
		float flChargeTime = gpGlobals->time - m_flChargeStart;
		m_flChargeStart = 0;
		m_iChargeState = 0;
		m_flChargeAnimEnd = 0;

		if ( CrowbarNoSecondary() )
			return;

		// Tiempo minimo de carga: 1.0 segundo para coincidir con el audio
		if ( flChargeTime >= 1.0f )
		{
			UTIL_MakeVectors( m_pPlayer->pev->v_angle );
			Vector vecSrc = m_pPlayer->GetGunPosition();
			Vector vecEnd = vecSrc + gpGlobals->v_forward * 90.0f;

			TraceResult tr;
			memset( &tr, 0, sizeof( tr ) );
			tr.flFraction = 1.0f;
			UTIL_TraceLine( vecSrc, vecEnd, dont_ignore_monsters, ENT(m_pPlayer->pev), &tr );

#if !CLIENT_DLL
			if ( tr.flFraction >= 1.0f )
			{
				UTIL_TraceHull( vecSrc, vecEnd, dont_ignore_monsters, head_hull, ENT(m_pPlayer->pev), &tr );
				if ( tr.flFraction < 1.0f )
				{
					CBaseEntity *pHit = CBaseEntity::Instance( tr.pHit );
					if ( !pHit || pHit->IsBSPModel() )
						FindHullIntersection( vecSrc, tr, VEC_DUCK_HULL_MIN, VEC_DUCK_HULL_MAX, m_pPlayer->edict() );
				}
			}
#endif

			int iHitAnim = ( tr.flFraction < 1.0f ) ? CROWBAR_SATTACKHIT : CROWBAR_SATTACKMISS;
			float flAnimDur = CrowbarSeqDuration( iHitAnim, 47.0f / 24.0f );

			SendWeaponAnim( iHitAnim );
			m_pPlayer->SetAnimation( PLAYER_ATTACK1 );
			m_pPlayer->pev->punchangle.x = -14;

#if !CLIENT_DLL
			STOP_SOUND( ENT(m_pPlayer->pev), CHAN_VOICE, "weapons/Crowbar/subulawa.wav" );
			EMIT_SOUND( ENT(m_pPlayer->pev), CHAN_WEAPON, "weapons/Crowbar/subulawa2.wav", 1.0, ATTN_NORM );
			UTIL_ScreenShake( m_pPlayer->pev->origin, 14.0, 110.0, 0.8, 256 );

			if ( tr.flFraction < 1.0f )
			{
				CBaseEntity *pEntity = CBaseEntity::Instance( tr.pHit );
				if ( pEntity )
				{
					BOOL bWasAlive = pEntity->IsAlive();

					ClearMultiDamage();
					pEntity->TraceAttack( m_pPlayer->pev, 850.0f, gpGlobals->v_forward, &tr, DMG_CLUB | DMG_ALWAYSGIB );
					ApplyMultiDamage( m_pPlayer->pev, m_pPlayer->pev );

					// Si estaba vivo y este golpe lo mato, reproduce cbarkill.wav
					if ( bWasAlive && !pEntity->IsAlive() )
					{
						EMIT_SOUND( ENT(m_pPlayer->pev), CHAN_ITEM, "weapons/Crowbar/cbarkill.wav", 1.0, ATTN_NORM );
					}

					// Empuje brutal hacia adelante y arriba
					if ( pEntity->IsAlive() || pEntity->pev->movetype == MOVETYPE_STEP || pEntity->pev->movetype == MOVETYPE_WALK )
					{
						pEntity->pev->velocity = pEntity->pev->velocity + gpGlobals->v_forward * 950 + Vector(0, 0, 380);
					}
				}
				DecalGunshot( &tr, BULLET_PLAYER_CROWBAR );
			}
#endif

			// Descanso de 1.0 segundo antes de volver a atacar, y protege los 47 frames del golpe
			m_flNextPrimaryAttack = UTIL_WeaponTimeBase() + 1.0f;
			m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 1.0f;
			m_flAttackAnimEnd = gpGlobals->time + flAnimDur;
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + flAnimDur;
		}
		else
		{
#if !CLIENT_DLL
			STOP_SOUND( ENT(m_pPlayer->pev), CHAN_VOICE, "weapons/Crowbar/subulawa.wav" );
#endif
			SendWeaponAnim( CROWBAR_IDLE );
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + CrowbarSeqDuration( CROWBAR_IDLE, 5.3f );
		}
		return;
	}

	// No interrumpir golpes ni el draw mientras se estan reproduciendo
	if ( gpGlobals->time < m_flAttackAnimEnd )
		return;

	// 2. Animaciones de +supercorrer (runstart -> run1 -> runend)
	bool bRunningNow = ( CrowbarIsSprinting( m_pPlayer ) && m_pPlayer->pev->velocity.Length2D() > 180.0f );

	if ( bRunningNow )
	{
		if ( m_iRunState == 0 || m_iRunState == 3 )
		{
			SendWeaponAnim( CROWBAR_RUNSTART );
			m_iRunState = 1;
			m_flRunStateTime = gpGlobals->time + CrowbarSeqDuration( CROWBAR_RUNSTART, 0.35f );
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 10.0f;
		}
		else if ( m_iRunState == 1 && gpGlobals->time >= m_flRunStateTime )
		{
			SendWeaponAnim( CROWBAR_RUN1 );
			m_iRunState = 2;
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 10.0f;
		}
		return;
	}
	else
	{
		if ( m_iRunState == 1 || m_iRunState == 2 )
		{
			SendWeaponAnim( CROWBAR_RUNEND );
			m_iRunState = 3;
			m_flRunStateTime = gpGlobals->time + CrowbarSeqDuration( CROWBAR_RUNEND, 0.35f );
			m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 10.0f;
			return;
		}
		else if ( m_iRunState == 3 )
		{
			if ( gpGlobals->time >= m_flRunStateTime )
			{
				m_iRunState = 0;
				SendWeaponAnim( CROWBAR_IDLE );
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + CrowbarSeqDuration( CROWBAR_IDLE, 5.3f );
			}
			return;
		}
	}

	// 3. Reposo normal de la palanca
	if ( m_flTimeWeaponIdle < UTIL_WeaponTimeBase() )
	{
		int iAnim;
		float flRand = UTIL_SharedRandomFloat( m_pPlayer->random_seed, 0, 1 );
		if ( flRand > 0.85f )
			iAnim = CROWBAR_IDLE2;
		else if ( flRand > 0.70f )
			iAnim = CROWBAR_IDLE3;
		else
			iAnim = CROWBAR_IDLE;

		SendWeaponAnim( iAnim );
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + CrowbarSeqDuration( iAnim, 5.3f );
	}
}