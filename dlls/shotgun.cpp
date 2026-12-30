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
*   Valve LLC.  All other use, distribution, and modification is prohibited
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
#include "shake.h"

// special deathmatch shotgun spreads
#define VECTOR_CONE_DM_SHOTGUN	Vector( 0.08716, 0.04362, 0.00 )// 10 degrees by 5 degrees
#define VECTOR_CONE_DM_DOUBLESHOTGUN Vector( 0.17365, 0.04362, 0.00 ) // 20 degrees by 5 degrees

enum shotgun_e
{
	SHOTGUN_IDLE = 0,
	SHOTGUN_FIRE,
	SHOTGUN_FIRE2,
	SHOTGUN_RELOAD,
	SHOTGUN_PUMP,
	SHOTGUN_START_RELOAD,
	SHOTGUN_DRAW,
	SHOTGUN_HOLSTER,
	SHOTGUN_IDLE4,
	SHOTGUN_IDLE_DEEP
};

LINK_ENTITY_TO_CLASS( weapon_shotgun, CShotgun )

#if !CLIENT_DLL
static int g_iShotgunFireSprite = 0;
static int g_iShotgunExplodeSprite = 0;
static int g_iShotgunSmokeSprite = 0;

void Fire_EnsurePrecache( void )
{
	g_iShotgunFireSprite    = PRECACHE_MODEL( "sprites/Fuego.spr" );
	g_iShotgunExplodeSprite = PRECACHE_MODEL( "sprites/FuegoExplode.spr" );
	g_iShotgunSmokeSprite   = PRECACHE_MODEL( "sprites/steam1.spr" );
	PRECACHE_SOUND( "weapons/explode3.wav" );
}

static void Shotgun_SpawnSprite( const Vector &vecPos, int iSprite, int iScale, int iBright )
{
	if( iSprite <= 0 )
		return;

	MESSAGE_BEGIN( MSG_PVS, SVC_TEMPENTITY, vecPos );
		WRITE_BYTE( TE_SPRITE );
		WRITE_COORD( vecPos.x );
		WRITE_COORD( vecPos.y );
		WRITE_COORD( vecPos.z );
		WRITE_SHORT( iSprite );
		WRITE_BYTE( iScale );
		WRITE_BYTE( iBright );
	MESSAGE_END();
}

static void Fire_SpawnSmokeAndLight( const Vector &vecPos, const Vector &vecSmokePos )
{
	if( g_iShotgunSmokeSprite > 0 )
	{
		MESSAGE_BEGIN( MSG_PVS, SVC_TEMPENTITY, vecSmokePos );
			WRITE_BYTE( TE_SMOKE );
			WRITE_COORD( vecSmokePos.x );
			WRITE_COORD( vecSmokePos.y );
			WRITE_COORD( vecSmokePos.z );
			WRITE_SHORT( g_iShotgunSmokeSprite );
			WRITE_BYTE( 9 );
			WRITE_BYTE( 14 );
		MESSAGE_END();
	}

	MESSAGE_BEGIN( MSG_PVS, SVC_TEMPENTITY, vecPos );
		WRITE_BYTE( TE_DLIGHT );
		WRITE_COORD( vecPos.x );
		WRITE_COORD( vecPos.y );
		WRITE_COORD( vecPos.z );
		WRITE_BYTE( 9 );
		WRITE_BYTE( 255 );
		WRITE_BYTE( 120 );
		WRITE_BYTE( 25 );
		WRITE_BYTE( 6 );
		WRITE_BYTE( 0 );
	MESSAGE_END();
}

static void Shotgun_SpawnFireBurst( CBaseEntity *pVictim )
{
	if( !pVictim || g_iShotgunExplodeSprite <= 0 )
		return;

	Vector vecMin = pVictim->pev->absmin;
	Vector vecMax = pVictim->pev->absmax;
	float flH = vecMax.z - vecMin.z;
	Vector vecChest( ( vecMin.x + vecMax.x ) * 0.5f, ( vecMin.y + vecMax.y ) * 0.5f, vecMin.z + flH * 0.55f );

	Shotgun_SpawnSprite( vecChest, g_iShotgunExplodeSprite, 11, 240 );
}

BOOL Fire_IsExplosiveBarrel( CBaseEntity *pEnt )
{
	if( !pEnt || pEnt->pev->takedamage == DAMAGE_NO || pEnt->pev->health <= 0.0f )
		return FALSE;

	if( !FClassnameIs( pEnt->pev, "func_breakable" ) && !FClassnameIs( pEnt->pev, "func_pushable" ) )
		return FALSE;

	return ( pEnt->pev->impulse > 0 );
}

static BOOL Shotgun_IsExplosiveBarrel( CBaseEntity *pEnt )
{
	return Fire_IsExplosiveBarrel( pEnt );
}

class CPlayerBurn : public CBaseEntity
{
public:
	void Spawn( void )
	{
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		m_iRunTicks = 0;

		CBaseEntity *pEnt = (CBaseEntity *)m_hTarget;
		m_bInfinite = FALSE;
		if( pEnt && pEnt->IsPlayer() && pEnt->pev->armorvalue > 0.0f )
		{
			m_flEndTime = gpGlobals->time + 1.0f;
		}
		else
		{
			m_flEndTime = gpGlobals->time + 2.5f;
		}

		SetThink( &CPlayerBurn::BurnThink );
		pev->nextthink = gpGlobals->time + 0.1f;
	}

	int ObjectCaps( void ) { return FCAP_DONT_SAVE; }

	void EXPORT BurnThink( void )
	{
		CBaseEntity *pEnt = (CBaseEntity *)m_hTarget;
		if( !pEnt || !pEnt->IsPlayer() || !pEnt->IsAlive() )
		{
			UTIL_Remove( this );
			return;
		}

		CBasePlayer *pPlayer = (CBasePlayer *)pEnt;
		if( pPlayer->pev->waterlevel >= 1 || UTIL_PointContents( pPlayer->pev->origin ) == CONTENTS_WATER || UTIL_PointContents( pPlayer->pev->origin ) == CONTENTS_SLIME )
		{
			UTIL_Remove( this );
			return;
		}

		// Correr rapido apaga el fuego con el viento
		if( pPlayer->pev->velocity.Length2D() >= 330.0f )
		{
			m_iRunTicks++;
			if( m_iRunTicks >= 2 )
			{
				if( g_iShotgunSmokeSprite > 0 )
				{
					Vector vecSteam = pPlayer->pev->origin + Vector( 0, 0, 12.0f );
					MESSAGE_BEGIN( MSG_PVS, SVC_TEMPENTITY, vecSteam );
						WRITE_BYTE( TE_SMOKE );
						WRITE_COORD( vecSteam.x );
						WRITE_COORD( vecSteam.y );
						WRITE_COORD( vecSteam.z );
						WRITE_SHORT( g_iShotgunSmokeSprite );
						WRITE_BYTE( 10 );
						WRITE_BYTE( 16 );
					MESSAGE_END();
				}
				UTIL_Remove( this );
				return;
			}
		}
		else
		{
			m_iRunTicks = 0;
		}

		// Con bateria HEV dura 1s; sin bateria dura menos de 3s (2.5s)
		if( gpGlobals->time >= m_flEndTime )
		{
			UTIL_Remove( this );
			return;
		}

		CBaseEntity *pAttacker = (CBaseEntity *)m_hAttacker;
		pPlayer->TakeDamage( pAttacker ? pAttacker->pev : pev, pAttacker ? pAttacker->pev : pev, 3.0f, DMG_BURN | DMG_NEVERGIB );
		UTIL_ScreenFade( pPlayer, Vector( 255, 90, 15 ), 0.25f, 0.04f, 35, FFADE_IN );

		Vector vecWaist = pPlayer->pev->origin - Vector( 0, 0, 8.0f );
		Shotgun_SpawnSprite( vecWaist, g_iShotgunFireSprite, 5, 175 );
		Fire_SpawnSmokeAndLight( vecWaist, pPlayer->pev->origin + Vector( 0, 0, 18.0f ) );

		pev->nextthink = gpGlobals->time + 0.25f;
	}

	EHANDLE m_hTarget;
	EHANDLE m_hAttacker;
	BOOL    m_bInfinite;
	float   m_flEndTime;
	int     m_iRunTicks;
};

LINK_ENTITY_TO_CLASS( env_plrburn, CPlayerBurn )

void Fire_IgnitePlayer( CBasePlayer *pPlayer, CBaseEntity *pAttacker )
{
	if( !pPlayer || !pPlayer->IsAlive() || pPlayer->pev->waterlevel >= 1 || UTIL_PointContents( pPlayer->pev->origin ) == CONTENTS_WATER || UTIL_PointContents( pPlayer->pev->origin ) == CONTENTS_SLIME )
		return;

	CBaseEntity *pExisting = NULL;
	while( ( pExisting = UTIL_FindEntityByClassname( pExisting, "env_plrburn" ) ) != NULL )
	{
		CPlayerBurn *pBurn = (CPlayerBurn *)pExisting;
		if( pBurn->m_hTarget.Get() == pPlayer->edict() )
		{
			pBurn->m_bInfinite = FALSE;
			float flDur = ( pPlayer->pev->armorvalue > 0.0f ) ? 1.0f : 2.5f;
			pBurn->m_flEndTime = gpGlobals->time + flDur;
			return;
		}
	}

	CPlayerBurn *pBurn = GetClassPtr( (CPlayerBurn *)NULL );
	if( pBurn )
	{
		pBurn->pev->classname = MAKE_STRING( "env_plrburn" );
		pBurn->m_hTarget = pPlayer;
		pBurn->m_hAttacker = pAttacker;
		pBurn->Spawn();
	}
}

class CShotgunBurn : public CBaseEntity
{
public:
	void Spawn( void )
	{
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		m_flCorpseBurnTime = 0.0f;
		if( m_flDuration <= 0.0f )
			m_flDuration = 30.0f;
		m_flEndTime = gpGlobals->time + m_flDuration;
		SetThink( &CShotgunBurn::BurnThink );
		pev->nextthink = gpGlobals->time + 0.1f;
	}

	int ObjectCaps( void ) { return FCAP_DONT_SAVE; }

	void EXPORT BurnThink( void )
	{
		CBaseEntity *pVictim = (CBaseEntity *)m_hTarget;
		if( !pVictim || !pVictim->pev || pVictim->pev->waterlevel >= 1 )
		{
			UTIL_Remove( this );
			return;
		}

		CBaseEntity *pAttacker = (CBaseEntity *)m_hAttacker;
		CBasePlayer *pAttackerPlr = ( pAttacker && pAttacker->IsPlayer() ) ? (CBasePlayer *)pAttacker : NULL;

		Vector vecMin = pVictim->pev->absmin;
		Vector vecMax = pVictim->pev->absmax;
		float flH = vecMax.z - vecMin.z;
		if( flH < 8.0f ) flH = 8.0f;
		float flMidX = ( vecMin.x + vecMax.x ) * 0.5f;
		float flMidY = ( vecMin.y + vecMax.y ) * 0.5f;

		Vector vecChest( flMidX, flMidY, vecMin.z + flH * 0.55f );
		Vector vecUpper( flMidX + RANDOM_FLOAT( -8.0f, 8.0f ), flMidY + RANDOM_FLOAT( -8.0f, 8.0f ), vecMin.z + flH * 0.80f );
		Vector vecHead ( flMidX, flMidY, vecMin.z + flH * 0.95f );

		if( !pVictim->IsAlive() )
		{
			if( !m_bExplodeCorpse )
			{
				UTIL_Remove( this );
				return;
			}

			// Cadaver en llamas del revolver hasta explotar y propagar fuego
			if( pVictim->pev->effects & EF_NODRAW )
			{
				UTIL_Remove( this );
				return;
			}

			m_flCorpseBurnTime += 0.5f;
			Shotgun_SpawnSprite( vecChest, g_iShotgunFireSprite, 9, 230 );
			Shotgun_SpawnSprite( vecUpper, g_iShotgunFireSprite, 7, 220 );
			Fire_SpawnSmokeAndLight( vecChest, vecHead );

			if( m_flCorpseBurnTime >= 3.0f )
			{
				Shotgun_SpawnSprite( vecChest, g_iShotgunExplodeSprite, 16, 255 );
				EMIT_SOUND( ENT( pev ), CHAN_AUTO, "weapons/explode3.wav", 0.9f, ATTN_NORM );
				UTIL_ScreenShake( vecChest, 6.0f, 120.0f, 0.5f, 220.0f );

				pVictim->pev->takedamage = DAMAGE_YES;
				pVictim->TakeDamage( pAttacker ? pAttacker->pev : pev, pAttacker ? pAttacker->pev : pev, 250.0f, DMG_BLAST | DMG_ALWAYSGIB );

				Fire_SpawnBurstAt( vecChest, 160.0f, pAttackerPlr, FALSE );
				UTIL_Remove( this );
				return;
			}

			pev->nextthink = gpGlobals->time + 0.5f;
			return;
		}

		if( gpGlobals->time >= m_flEndTime )
		{
			UTIL_Remove( this );
			return;
		}

		pVictim->TakeDamage( pAttacker ? pAttacker->pev : pev, pAttacker ? pAttacker->pev : pev, 15.0f, DMG_BURN | DMG_NEVERGIB );

		// Llamas en pecho/torso y hombros/cabeza
		Shotgun_SpawnSprite( vecChest, g_iShotgunFireSprite, 8, 220 );
		Shotgun_SpawnSprite( vecUpper, g_iShotgunFireSprite, 6, 210 );
		Fire_SpawnSmokeAndLight( vecChest, vecHead );

		// Propagacion: si un NPC en llamas se acerca o choca con otro NPC, lo incendia
		CBaseEntity *pNear = NULL;
		while( ( pNear = UTIL_FindEntityInSphere( pNear, vecChest, 54.0f ) ) != NULL )
		{
			if( pNear == pVictim || !pNear->MyMonsterPointer() || !pNear->IsAlive() )
				continue;
			if( pAttackerPlr && pAttackerPlr->IRelationship( pNear ) == R_AL )
				continue;

			Fire_IgniteNPC( pNear, pAttackerPlr, 30.0f, FALSE );
		}

		pev->nextthink = gpGlobals->time + 0.5f;
	}

	EHANDLE m_hTarget;
	EHANDLE m_hAttacker;
	float   m_flDuration;
	float   m_flEndTime;
	float   m_flCorpseBurnTime;
	BOOL    m_bExplodeCorpse;
};

LINK_ENTITY_TO_CLASS( env_sgburn, CShotgunBurn )

void Fire_IgniteNPC( CBaseEntity *pVictim, CBasePlayer *pAttacker, float flDuration, BOOL bExplodeCorpse )
{
	if( !pVictim || !pVictim->pev )
		return;
	if( !pVictim->IsAlive() && !bExplodeCorpse )
		return;
	if( !pVictim->MyMonsterPointer() )
		return;

	CBaseEntity *pExisting = NULL;
	while( ( pExisting = UTIL_FindEntityByClassname( pExisting, "env_sgburn" ) ) != NULL )
	{
		CShotgunBurn *pBurn = (CShotgunBurn *)pExisting;
		if( pBurn->m_hTarget.Get() == pVictim->edict() )
		{
			pBurn->m_hAttacker = pAttacker;
			pBurn->m_flEndTime = gpGlobals->time + flDuration;
			if( bExplodeCorpse )
				pBurn->m_bExplodeCorpse = TRUE;
			return;
		}
	}

	CShotgunBurn *pBurn = GetClassPtr( (CShotgunBurn *)NULL );
	if( pBurn )
	{
		pBurn->pev->classname = MAKE_STRING( "env_sgburn" );
		pBurn->m_hTarget = pVictim;
		pBurn->m_hAttacker = pAttacker;
		pBurn->m_flDuration = flDuration;
		pBurn->m_bExplodeCorpse = bExplodeCorpse;
		pBurn->Spawn();
	}
}

static void Shotgun_ApplyBurn( CBaseEntity *pVictim, CBasePlayer *pAttacker )
{
	Fire_IgniteNPC( pVictim, pAttacker, 30.0f, FALSE );
}

class CShotgunPropFire : public CBaseEntity
{
public:
	void Spawn( void )
	{
		pev->movetype = MOVETYPE_NONE;
		pev->solid = SOLID_NOT;
		float flLife = m_bExplode ? 4.0f : ( ( m_flDuration > 0.0f ) ? m_flDuration : 10.0f );
		m_flEndTime = gpGlobals->time + flLife;
		SetThink( &CShotgunPropFire::FireThink );
		pev->nextthink = gpGlobals->time + 0.1f;
	}

	int ObjectCaps( void ) { return FCAP_DONT_SAVE; }

	void EXPORT FireThink( void )
	{
		CBaseEntity *pAttacker = (CBaseEntity *)m_hAttacker;
		CBasePlayer *pAttackerPlr = ( pAttacker && pAttacker->IsPlayer() ) ? (CBasePlayer *)pAttacker : NULL;
		Vector vecPos = pev->origin;

		if( m_bExplode )
		{
			CBaseEntity *pBarrel = (CBaseEntity *)m_hTarget;
			if( !Shotgun_IsExplosiveBarrel( pBarrel ) )
			{
				UTIL_Remove( this );
				return;
			}
			vecPos = pBarrel->Center();
			if( gpGlobals->time >= m_flEndTime )
			{
				float flKillDmg = Q_max( pBarrel->pev->health, 1.0f ) + 500.0f;
				pBarrel->TakeDamage( pAttacker ? pAttacker->pev : pev, pAttacker ? pAttacker->pev : pev, flKillDmg, DMG_BLAST | DMG_BURN );
				UTIL_Remove( this );
				return;
			}
		}
		else
		{
			if( gpGlobals->time >= m_flEndTime || UTIL_PointContents( vecPos ) == CONTENTS_WATER || UTIL_PointContents( vecPos ) == CONTENTS_SLIME )
			{
				UTIL_Remove( this );
				return;
			}

			// Fuego en el piso prende solo si realmente tocas/te acercas a las llamas
			float flTouchRadius = m_bCanBurnPlayer ? 46.0f : 48.0f;
			CBaseEntity *pNear = NULL;
			while( ( pNear = UTIL_FindEntityInSphere( pNear, vecPos, flTouchRadius ) ) != NULL )
			{
				if( !pNear->IsAlive() )
					continue;

				if( pNear->IsPlayer() )
				{
					if( m_bCanBurnPlayer )
						Fire_IgnitePlayer( (CBasePlayer *)pNear, pAttacker );
					continue;
				}

				if( !pNear->MyMonsterPointer() )
					continue;
				if( pAttackerPlr && pAttackerPlr->IRelationship( pNear ) == R_AL )
					continue;

				Fire_IgniteNPC( pNear, pAttackerPlr, 30.0f, FALSE );
			}
		}

		Shotgun_SpawnSprite( vecPos, g_iShotgunFireSprite, 8, 220 );
		Fire_SpawnSmokeAndLight( vecPos, vecPos + Vector( 0, 0, 14.0f ) );

		pev->nextthink = gpGlobals->time + 0.5f;
	}

	EHANDLE m_hTarget;
	EHANDLE m_hAttacker;
	BOOL    m_bExplode;
	BOOL    m_bCanBurnPlayer;
	float   m_flDuration;
	float   m_flEndTime;
};

LINK_ENTITY_TO_CLASS( env_sgpropfire, CShotgunPropFire )

void Fire_IgniteBarrel( CBaseEntity *pBarrel, CBasePlayer *pAttacker )
{
	if( !Fire_IsExplosiveBarrel( pBarrel ) )
		return;

	// No reiniciar el temporizador si el barril ya se esta quemando
	CBaseEntity *pExisting = NULL;
	while( ( pExisting = UTIL_FindEntityByClassname( pExisting, "env_sgpropfire" ) ) != NULL )
	{
		CShotgunPropFire *pFire = (CShotgunPropFire *)pExisting;
		if( pFire->m_bExplode && pFire->m_hTarget.Get() == pBarrel->edict() )
			return;
	}

	CShotgunPropFire *pFire = GetClassPtr( (CShotgunPropFire *)NULL );
	if( pFire )
	{
		pFire->pev->classname = MAKE_STRING( "env_sgpropfire" );
		pFire->pev->origin = pBarrel->Center();
		pFire->m_hTarget = pBarrel;
		pFire->m_hAttacker = pAttacker;
		pFire->m_bExplode = TRUE;
		pFire->m_bCanBurnPlayer = FALSE;
		pFire->m_flDuration = 4.0f;
		pFire->Spawn();
	}
}

static void Shotgun_IgniteBarrel( CBaseEntity *pBarrel, CBasePlayer *pAttacker )
{
	Fire_IgniteBarrel( pBarrel, pAttacker );
}

void Fire_SpawnFloorFire( const Vector &vecPos, CBasePlayer *pAttacker, float flDuration, BOOL bCanBurnPlayer )
{
	int iContents = UTIL_PointContents( vecPos );
	if( iContents == CONTENTS_WATER || iContents == CONTENTS_SLIME )
		return;

	CBaseEntity *pExisting = NULL;
	while( ( pExisting = UTIL_FindEntityByClassname( pExisting, "env_sgpropfire" ) ) != NULL )
	{
		CShotgunPropFire *pFire = (CShotgunPropFire *)pExisting;
		if( !pFire->m_bExplode && ( pFire->pev->origin - vecPos ).Length() < 28.0f )
		{
			if( bCanBurnPlayer )
				pFire->m_bCanBurnPlayer = TRUE;
			float flNewEnd = gpGlobals->time + flDuration;
			if( flNewEnd > pFire->m_flEndTime )
				pFire->m_flEndTime = flNewEnd;
			return;
		}
	}

	CShotgunPropFire *pFire = GetClassPtr( (CShotgunPropFire *)NULL );
	if( pFire )
	{
		pFire->pev->classname = MAKE_STRING( "env_sgpropfire" );
		UTIL_SetOrigin( pFire->pev, vecPos );
		pFire->m_hTarget = NULL;
		pFire->m_hAttacker = pAttacker;
		pFire->m_bExplode = FALSE;
		pFire->m_bCanBurnPlayer = bCanBurnPlayer;
		pFire->m_flDuration = flDuration;
		pFire->Spawn();
	}
}

static void Shotgun_SpawnWorldFire( const Vector &vecPos, CBasePlayer *pAttacker )
{
	Fire_SpawnFloorFire( vecPos, pAttacker, 10.0f, FALSE );
}

void Fire_SpawnBurstAt( const Vector &vecPos, float flRadius, CBasePlayer *pAttacker, BOOL bExplodeCorpse )
{
	Shotgun_SpawnSprite( vecPos, g_iShotgunExplodeSprite, 14, 250 );

	CBaseEntity *pEnt = NULL;
	while( ( pEnt = UTIL_FindEntityInSphere( pEnt, vecPos, flRadius ) ) != NULL )
	{
		if( pEnt == pAttacker )
			continue;

		if( Fire_IsExplosiveBarrel( pEnt ) )
		{
			Fire_IgniteBarrel( pEnt, pAttacker );
			continue;
		}

		if( !pEnt->MyMonsterPointer() || !pEnt->IsAlive() )
			continue;
		if( pAttacker && pAttacker->IRelationship( pEnt ) == R_AL )
			continue;

		Fire_IgniteNPC( pEnt, pAttacker, 30.0f, bExplodeCorpse );
	}
}
#endif

void CShotgun::Spawn()
{
	Precache();
	m_iId = WEAPON_SHOTGUN;
	SET_MODEL( ENT( pev ), "models/w_shotgun.mdl" );

	m_iDefaultAmmo = SHOTGUN_DEFAULT_GIVE;

	FallInit();// get ready to fall
}

void CShotgun::Precache( void )
{
	PRECACHE_MODEL( "models/v_shotgun.mdl" );
	PRECACHE_MODEL( "models/w_shotgun.mdl" );
	PRECACHE_MODEL( "models/p_shotgun.mdl" );

	m_iShell = PRECACHE_MODEL( "models/shotgunshell.mdl" );// shotgun shell

	PRECACHE_SOUND( "items/9mmclip1.wav" );

	PRECACHE_SOUND( "weapons/dbarrel1.wav" );//shotgun
	PRECACHE_SOUND( "weapons/sbarrel1.wav" );//shotgun

	PRECACHE_SOUND( "weapons/reload1.wav" );	// shotgun reload
	PRECACHE_SOUND( "weapons/reload3.wav" );	// shotgun reload

	//PRECACHE_SOUND( "weapons/sshell1.wav" );	// shotgun reload - played on client
	//PRECACHE_SOUND( "weapons/sshell3.wav" );	// shotgun reload - played on client
	
	PRECACHE_SOUND( "weapons/357_cock1.wav" ); // gun empty sound
	PRECACHE_SOUND( "weapons/scock1.wav" );	// cock gun
#if !CLIENT_DLL
	PRECACHE_SOUND( "weapons/Shotgun/attack3.wav" );
	Fire_EnsurePrecache();
#endif

	m_usSingleFire = PRECACHE_EVENT( 1, "events/shotgun1.sc" );
	m_usDoubleFire = PRECACHE_EVENT( 1, "events/shotgun2.sc" );
}

int CShotgun::AddToPlayer( CBasePlayer *pPlayer )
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

int CShotgun::GetItemInfo( ItemInfo *p )
{
	p->pszName = STRING( pev->classname );
	p->pszAmmo1 = "buckshot";
	p->iMaxAmmo1 = BUCKSHOT_MAX_CARRY;
	p->pszAmmo2 = NULL;
	p->iMaxAmmo2 = -1;
	p->iMaxClip = SHOTGUN_MAX_CLIP;
	p->iSlot = 2;
	p->iPosition = 1;
	p->iFlags = 0;
	p->iId = m_iId = WEAPON_SHOTGUN;
	p->iWeight = SHOTGUN_WEIGHT;

	return 1;
}

BOOL CShotgun::Deploy()
{
	return DefaultDeploy( "models/v_shotgun.mdl", "models/p_shotgun.mdl", SHOTGUN_DRAW, "shotgun" );
}

void CShotgun::PrimaryAttack()
{
	// don't fire underwater
	if( m_pPlayer->pev->waterlevel == 3 )
	{
		PlayEmptySound();
		m_flNextPrimaryAttack = GetNextAttackDelay( 0.15f );
		return;
	}

	if( m_iClip <= 0 )
	{
		Reload();
		if( m_iClip == 0 )
			PlayEmptySound();
		return;
	}

	m_pPlayer->m_iWeaponVolume = LOUD_GUN_VOLUME;
	m_pPlayer->m_iWeaponFlash = NORMAL_GUN_FLASH;

	m_iClip--;

	int flags;
#if CLIENT_WEAPONS
	flags = FEV_NOTHOST;
#else
	flags = 0;
#endif
	m_pPlayer->pev->effects = (int)( m_pPlayer->pev->effects ) | EF_MUZZLEFLASH;

	// player "shoot" animation
	m_pPlayer->SetAnimation( PLAYER_ATTACK1 );

	Vector vecSrc = m_pPlayer->GetGunPosition();
	Vector vecAiming = m_pPlayer->GetAutoaimVector( AUTOAIM_5DEGREES );

	Vector vecDir;

#if CLIENT_DLL
	if( bIsMultiplayer() )
#else
	if( g_pGameRules->IsMultiplayer() )
#endif
	{
		vecDir = m_pPlayer->FireBulletsPlayer( 4, vecSrc, vecAiming, VECTOR_CONE_DM_SHOTGUN, 2048, BULLET_PLAYER_BUCKSHOT, 0, 0, m_pPlayer->pev, m_pPlayer->random_seed );
	}
	else
	{
		// regular old, untouched spread. 
		vecDir = m_pPlayer->FireBulletsPlayer( 6, vecSrc, vecAiming, VECTOR_CONE_10DEGREES, 2048, BULLET_PLAYER_BUCKSHOT, 0, 0, m_pPlayer->pev, m_pPlayer->random_seed );
	}

	PLAYBACK_EVENT_FULL( flags, m_pPlayer->edict(), m_usSingleFire, 0.0, g_vecZero, g_vecZero, vecDir.x, vecDir.y, 0, 0, 0, 0 );

	if( !m_iClip && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 )
		// HEV suit - indicate out of ammo condition
		m_pPlayer->SetSuitUpdate( "!HEV_AMO0", FALSE, 0 );

	//if( m_iClip != 0 )
		m_flPumpTime = gpGlobals->time + 0.5f;

	m_flNextPrimaryAttack = GetNextAttackDelay( 0.75f );
	m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 0.75f;
	if( m_iClip != 0 )
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 5.0f;
	else
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.75f;
	m_fInSpecialReload = 0;
}

void CShotgun::SecondaryAttack( void )
{
	// don't fire underwater
	if( m_pPlayer->pev->waterlevel == 3 )
	{
		PlayEmptySound();
		m_flNextPrimaryAttack = GetNextAttackDelay( 0.15f );
		return;
	}

	if( m_iClip <= 1 )
	{
		Reload();
		PlayEmptySound();
		return;
	}

	m_pPlayer->m_iWeaponVolume = LOUD_GUN_VOLUME;
	m_pPlayer->m_iWeaponFlash = NORMAL_GUN_FLASH;

	m_iClip -= 2;

	int flags;
#if CLIENT_WEAPONS
	flags = FEV_NOTHOST;
#else
	flags = 0;
#endif
	m_pPlayer->pev->effects = (int)( m_pPlayer->pev->effects ) | EF_MUZZLEFLASH;

	// player "shoot" animation
	m_pPlayer->SetAnimation( PLAYER_ATTACK1 );

	Vector vecSrc = m_pPlayer->GetGunPosition();
	Vector vecAiming = m_pPlayer->GetAutoaimVector( AUTOAIM_5DEGREES );

	Vector vecDir;

#if CLIENT_DLL
	if( bIsMultiplayer() )
#else
	if( g_pGameRules->IsMultiplayer() )
#endif
	{
		// tuned for deathmatch
		vecDir = m_pPlayer->FireBulletsPlayer( 8, vecSrc, vecAiming, VECTOR_CONE_DM_DOUBLESHOTGUN, 2048, BULLET_PLAYER_BUCKSHOT, 0, 0, m_pPlayer->pev, m_pPlayer->random_seed );
	}
	else
	{
		// untouched default single player
		vecDir = m_pPlayer->FireBulletsPlayer( 12, vecSrc, vecAiming, VECTOR_CONE_10DEGREES, 2048, BULLET_PLAYER_BUCKSHOT, 0, 0, m_pPlayer->pev, m_pPlayer->random_seed );
	}

	PLAYBACK_EVENT_FULL( flags, m_pPlayer->edict(), m_usDoubleFire, 0.0f, g_vecZero, g_vecZero, vecDir.x, vecDir.y, 0, 0, 0, 0 );

#if !CLIENT_DLL
	// Empuje ligero en el 2do ataque de la escopeta
	{
		Vector vecFwd2 = vecAiming.Normalize();
		const float flPushRange = 280.0f;
		CBaseEntity *pPushEnt = NULL;
		while( ( pPushEnt = UTIL_FindEntityInSphere( pPushEnt, vecSrc, flPushRange ) ) != NULL )
		{
			if( pPushEnt == m_pPlayer || !pPushEnt->MyMonsterPointer() || !pPushEnt->IsAlive() )
				continue;

			if( m_pPlayer->IRelationship( pPushEnt ) == R_AL )
				continue;

			Vector vecTarget = pPushEnt->Center();
			Vector vecToTarget = vecTarget - vecSrc;
			float flDist = vecToTarget.Length();
			if( flDist < 1.0f || flDist > flPushRange )
				continue;

			Vector vecToDir = vecToTarget / flDist;
			if( DotProduct( vecFwd2, vecToDir ) < 0.80f )
				continue;

			TraceResult tr;
			UTIL_TraceLine( vecSrc, vecTarget, ignore_monsters, ENT( m_pPlayer->pev ), &tr );
			if( tr.flFraction < 1.0f && tr.pHit != pPushEnt->edict() )
				continue;

			float flFalloff = 1.0f - ( flDist / flPushRange );
			float flPush = 120.0f + 100.0f * flFalloff;
			Vector vecPushDir = vecToDir;
			vecPushDir.z = 0.0f;
			if( vecPushDir.Length() > 0.01f )
				vecPushDir = vecPushDir.Normalize();
			else
				vecPushDir = vecFwd2;

			pPushEnt->pev->flags &= ~FL_ONGROUND;
			pPushEnt->pev->velocity = pPushEnt->pev->velocity + vecPushDir * flPush + Vector( 0, 0, 75.0f );
		}
	}
#endif

	if( !m_iClip && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 )
		// HEV suit - indicate out of ammo condition
		m_pPlayer->SetSuitUpdate( "!HEV_AMO0", FALSE, 0 );

	//if( m_iClip != 0 )
		m_flPumpTime = gpGlobals->time + 0.95f;

	m_flNextPrimaryAttack = GetNextAttackDelay( 1.5f );
	m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 1.5f;
	if( m_iClip != 0 )
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 6.0f;
	else
		m_flTimeWeaponIdle = 1.5;

	m_fInSpecialReload = 0;
}

#if !CLIENT_DLL
void CShotgun::TertiaryAttack( void )
{
	if( m_flNextPrimaryAttack > UTIL_WeaponTimeBase() || m_pPlayer->m_flNextAttack > 0.0f )
		return;

	// No disparar bajo el agua
	if( m_pPlayer->pev->waterlevel == 3 )
	{
		PlayEmptySound();
		m_flNextPrimaryAttack = GetNextAttackDelay( 0.15f );
		return;
	}

	// Requiere 4 cartuchos de los 8
	if( m_iClip < 4 )
	{
		PlayEmptySound();
		ClientPrint( m_pPlayer->pev, HUD_PRINTCENTER, "Necesitas 4 cartuchos" );
		m_flNextPrimaryAttack = GetNextAttackDelay( 0.25f );
		return;
	}

	m_pPlayer->m_iWeaponVolume = LOUD_GUN_VOLUME;
	m_pPlayer->m_iWeaponFlash = BRIGHT_GUN_FLASH;

	m_iClip -= 4;

	m_pPlayer->pev->effects = (int)( m_pPlayer->pev->effects ) | EF_MUZZLEFLASH;
	m_pPlayer->SetAnimation( PLAYER_ATTACK1 );

	UTIL_MakeVectors( m_pPlayer->pev->v_angle );
	Vector vecSrc = m_pPlayer->GetGunPosition();
	Vector vecAiming = m_pPlayer->GetAutoaimVector( AUTOAIM_5DEGREES );
	Vector vecFwd = vecAiming.Normalize();

	// Perdigones normales (decals + spread)
	Vector vecDir = m_pPlayer->FireBulletsPlayer( 12, vecSrc, vecAiming, VECTOR_CONE_10DEGREES, 2048, BULLET_PLAYER_BUCKSHOT, 0, 0, m_pPlayer->pev, m_pPlayer->random_seed );

	// flags = 0 para que el cliente local reproduzca SHOTGUN_FIRE2 + weapons/dbarrel1.wav
	PLAYBACK_EVENT_FULL( 0, m_pPlayer->edict(), m_usDoubleFire, 0.0f, g_vecZero, g_vecZero, vecDir.x, vecDir.y, 0, 0, 0, 0 );

	// Sonido extra de habilidad en CHAN_AUTO (no corta dbarrel1.wav ni scock1.wav)
	EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_AUTO, "weapons/Shotgun/attack3.wav", 1.0f, ATTN_NORM, 0, PITCH_NORM );

	UTIL_ScreenShake( m_pPlayer->pev->origin, 6.0f, 120.0f, 0.45f, 256.0f );
	m_pPlayer->pev->punchangle.x -= 6.0f;

	// Onda de impacto + empuje suave + fuego (estilo Brutal HL v3)
	const float flRange = 340.0f;
	CBaseEntity *pEnt = NULL;
	while( ( pEnt = UTIL_FindEntityInSphere( pEnt, vecSrc, flRange ) ) != NULL )
	{
		if( pEnt == m_pPlayer )
			continue;

		// Prender barriles explosivos en el cono (explotan en 4 segundos)
		if( Shotgun_IsExplosiveBarrel( pEnt ) )
		{
			Vector vecBTarget = pEnt->Center();
			Vector vecBTo = vecBTarget - vecSrc;
			float flBDist = vecBTo.Length();
			if( flBDist >= 1.0f && flBDist <= flRange && DotProduct( vecFwd, vecBTo / flBDist ) >= 0.72f )
			{
				TraceResult trB;
				UTIL_TraceLine( vecSrc, vecBTarget, ignore_monsters, ENT( m_pPlayer->pev ), &trB );
				if( trB.flFraction >= 1.0f || trB.pHit == pEnt->edict() )
					Shotgun_IgniteBarrel( pEnt, m_pPlayer );
			}
			continue;
		}

		if( !pEnt->MyMonsterPointer() || !pEnt->IsAlive() )
			continue;

		// No empujar ni quemar aliados
		if( m_pPlayer->IRelationship( pEnt ) == R_AL )
			continue;

		Vector vecTarget = pEnt->Center();
		Vector vecToTarget = vecTarget - vecSrc;
		float flDist = vecToTarget.Length();
		if( flDist < 1.0f || flDist > flRange )
			continue;

		Vector vecToDir = vecToTarget / flDist;
		float flDot = DotProduct( vecFwd, vecToDir );
		if( flDot < 0.72f )
			continue;

		// Evitar atravesar paredes
		TraceResult tr;
		UTIL_TraceLine( vecSrc, vecTarget, ignore_monsters, ENT( m_pPlayer->pev ), &tr );
		if( tr.flFraction < 1.0f && tr.pHit != pEnt->edict() )
			continue;

		float flFalloff = 1.0f - ( flDist / flRange );
		if( flFalloff < 0.0f ) flFalloff = 0.0f;

		// Fuego expansivo en el pecho al impactar (incluso si muere de ese disparo)
		Shotgun_SpawnFireBurst( pEnt );

		// Cerca y al centro: suficiente dano para bajar 1-2; resto sobrevive y sale empujado
		float flExtraDmg = ( flDist <= 155.0f && flDot >= 0.88f ) ? 55.0f : ( 12.0f + 13.0f * flFalloff );
		pEnt->TakeDamage( m_pPlayer->pev, m_pPlayer->pev, flExtraDmg, DMG_BLAST | DMG_BURN );

		if( pEnt->IsAlive() )
		{
			// Empuje mas suave que el 2do ataque de palanca (palanca: 950 / 380)
			float flPush = 220.0f + 180.0f * flFalloff;
			Vector vecPushDir = vecToDir;
			vecPushDir.z = 0.0f;
			if( vecPushDir.Length() > 0.01f )
				vecPushDir = vecPushDir.Normalize();
			else
				vecPushDir = gpGlobals->v_forward;

			pEnt->pev->flags &= ~FL_ONGROUND;
			pEnt->pev->velocity = pEnt->pev->velocity + vecPushDir * flPush + Vector( 0, 0, 140.0f );

			// Prender en fuego al NPC
			Shotgun_ApplyBurn( pEnt, m_pPlayer );
		}
	}

	// Fuego persistente en obstaculos / paredes (10s) o barril impactado directo (4s)
	{
		Vector vecRayDirs[3];
		vecRayDirs[0] = vecFwd;
		vecRayDirs[1] = ( vecFwd + gpGlobals->v_right * 0.14f ).Normalize();
		vecRayDirs[2] = ( vecFwd - gpGlobals->v_right * 0.14f ).Normalize();
		for( int r = 0; r < 3; r++ )
		{
			TraceResult trObs;
			UTIL_TraceLine( vecSrc, vecSrc + vecRayDirs[r] * flRange, ignore_monsters, ENT( m_pPlayer->pev ), &trObs );
			if( trObs.flFraction < 1.0f )
			{
				CBaseEntity *pHit = trObs.pHit ? CBaseEntity::Instance( trObs.pHit ) : NULL;
				if( Shotgun_IsExplosiveBarrel( pHit ) )
					Shotgun_IgniteBarrel( pHit, m_pPlayer );
				else
					Shotgun_SpawnWorldFire( trObs.vecEndPos + trObs.vecPlaneNormal * 8.0f, m_pPlayer );
			}
		}
	}

	if( !m_iClip && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 )
		m_pPlayer->SetSuitUpdate( "!HEV_AMO0", FALSE, 0 );

	m_flPumpTime = gpGlobals->time + 0.95f;
	m_flNextPrimaryAttack = GetNextAttackDelay( 1.5f );
	m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 1.5f;
	if( m_iClip != 0 )
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 6.0f;
	else
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 1.5f;

	m_fInSpecialReload = 0;
}

// Dispatcher de habilidades +attack3 (por ahora solo escopeta)
void Player_DoAttack3( CBasePlayer *pPlayer )
{
	if( !pPlayer || !pPlayer->IsAlive() || !pPlayer->m_pActiveItem )
		return;

	if( pPlayer->m_pActiveItem->m_iId == WEAPON_SHOTGUN )
	{
		( (CShotgun *)pPlayer->m_pActiveItem )->TertiaryAttack();
	}
}
#endif

void CShotgun::Reload( void )
{
	if( m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] <= 0 || m_iClip == SHOTGUN_MAX_CLIP )
		return;

	// don't reload until recoil is done
	if( m_flNextPrimaryAttack > UTIL_WeaponTimeBase() )
		return;

	// check to see if we're ready to reload
	if( m_fInSpecialReload == 0 )
	{
		SendWeaponAnim( SHOTGUN_START_RELOAD );
		m_fInSpecialReload = 1;
		m_pPlayer->m_flNextAttack = UTIL_WeaponTimeBase() + 0.6f;
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.6f;
		m_flNextPrimaryAttack = GetNextAttackDelay( 1.0f );
		m_flNextSecondaryAttack = UTIL_WeaponTimeBase() + 1.0f;
		return;
	}
	else if( m_fInSpecialReload == 1 )
	{
		if( m_flTimeWeaponIdle > UTIL_WeaponTimeBase() )
			return;
		// was waiting for gun to move to side
		m_fInSpecialReload = 2;

		if( RANDOM_LONG( 0, 1 ) )
			EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/reload1.wav", 1, ATTN_NORM, 0, 85 + RANDOM_LONG( 0, 0x1f ) );
		else
			EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/reload3.wav", 1, ATTN_NORM, 0, 85 + RANDOM_LONG( 0, 0x1f ) );

		SendWeaponAnim( SHOTGUN_RELOAD );

		m_flNextReload = UTIL_WeaponTimeBase() + 0.5f;
		m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 0.5f;
	}
	else
	{
		// Add them to the clip
		m_iClip += 1;
		m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] -= 1;
		m_fInSpecialReload = 1;
	}
}

void CShotgun::ItemPostFrame( void )
{
	if( m_flPumpTime && m_flPumpTime < gpGlobals->time )
	{
		// play pumping sound
		EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/scock1.wav", 1, ATTN_NORM, 0, 95 + RANDOM_LONG( 0, 0x1f ) );
		m_flPumpTime = 0;
	}

	CBasePlayerWeapon::ItemPostFrame();
}

void CShotgun::WeaponIdle( void )
{
	ResetEmptySound();

	m_pPlayer->GetAutoaimVector( AUTOAIM_5DEGREES );

	if( m_flTimeWeaponIdle <  UTIL_WeaponTimeBase() )
	{
		if( m_iClip == 0 && m_fInSpecialReload == 0 && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] )
		{
			Reload();
		}
		else if( m_fInSpecialReload != 0 )
		{
			if( m_iClip != SHOTGUN_MAX_CLIP && m_pPlayer->m_rgAmmo[m_iPrimaryAmmoType] )
			{
				Reload();
			}
			else
			{
				// reload debounce has timed out
				SendWeaponAnim( SHOTGUN_PUMP );
				
				// play cocking sound
				EMIT_SOUND_DYN( ENT( m_pPlayer->pev ), CHAN_ITEM, "weapons/scock1.wav", 1, ATTN_NORM, 0, 95 + RANDOM_LONG( 0, 0x1f ) );
				m_fInSpecialReload = 0;
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + 1.5f;
			}
		}
		else
		{
			int iAnim;
			float flRand = UTIL_SharedRandomFloat( m_pPlayer->random_seed, 0, 1 );
			if( flRand <= 0.8f )
			{
				iAnim = SHOTGUN_IDLE_DEEP;
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + ( 60.0f / 12.0f );// * RANDOM_LONG( 2, 5 );
			}
			else if( flRand <= 0.95f )
			{
				iAnim = SHOTGUN_IDLE;
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + ( 20.0f / 9.0f );
			}
			else
			{
				iAnim = SHOTGUN_IDLE4;
				m_flTimeWeaponIdle = UTIL_WeaponTimeBase() + ( 20.0f / 9.0f );
			}
			SendWeaponAnim( iAnim );
		}
	}
}

class CShotgunAmmo : public CBasePlayerAmmo
{
	void Spawn( void )
	{ 
		Precache();
		SET_MODEL( ENT( pev ), "models/w_shotbox.mdl" );
		CBasePlayerAmmo::Spawn();
	}
	void Precache( void )
	{
		PRECACHE_MODEL( "models/w_shotbox.mdl" );
		PRECACHE_SOUND( "items/9mmclip1.wav" );
	}
	BOOL AddAmmo( CBaseEntity *pOther ) 
	{ 
		if( pOther->GiveAmmo( AMMO_BUCKSHOTBOX_GIVE, "buckshot", BUCKSHOT_MAX_CARRY ) != -1 )
		{
			EMIT_SOUND( ENT( pev ), CHAN_ITEM, "items/9mmclip1.wav", 1, ATTN_NORM );
			return TRUE;
		}
		return FALSE;
	}
};

LINK_ENTITY_TO_CLASS( ammo_buckshot, CShotgunAmmo )