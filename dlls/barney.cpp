/***
*
*	Copyright (c) 1996-2002, Valve LLC. All rights reserved.
*	
*	This product contains software technology licensed from Id 
*	Software, Inc. ("Id Technology").  Id Technology (c) 1996 Id Software, Inc. 
*	All Rights Reserved.
*
*   This source code contains proprietary and confidential information of
*   Valve LLC and its suppliers.  Access to this code is restricted to
*   persons who have executed a written SDK license with Valve.  Any access,
*   use or distribution of this code by or to any unlicensed person is illegal.
*
****/
//=========================================================
// monster template
//=========================================================
// UNDONE: Holster weapon?

#include	"extdll.h"
#include	"util.h"
#include	"cbase.h"
#include	"monsters.h"
#include	"talkmonster.h"
#include	"schedule.h"
#include	"defaultai.h"
#include	"scripted.h"
#include	"weapons.h"
#include	"soundent.h"

//=========================================================
// Monster's Anim Events Go Here
//=========================================================
#define		BARNEY_AE_DRAW		( 2 )
#define		BARNEY_AE_SHOOT		( 3 )
#define		BARNEY_AE_HOLSTER	( 4 )

#define	BARNEY_BODY_GUNHOLSTERED	0
#define	BARNEY_BODY_GUNDRAWN		1
#define BARNEY_BODY_GUNGONE		2

#define TASK_BA_MOVE_TO_TACTICAL	( LAST_TALKMONSTER_TASK + 1 )
#define TASK_BA_HEAL_DANCE			( LAST_TALKMONSTER_TASK + 2 )

#define SCHED_BA_MOVE_TO_TACTICAL	( LAST_TALKMONSTER_SCHEDULE + 1 )
#define SCHED_BA_HEAL_DANCE			( LAST_TALKMONSTER_SCHEDULE + 2 )
#define SCHED_BA_FLANK				( LAST_TALKMONSTER_SCHEDULE + 3 )
#define SCHED_BA_RETREAT_COVER		( LAST_TALKMONSTER_SCHEDULE + 4 )

class CBarney : public CTalkMonster
{
public:
	void Spawn( void );
	void Precache( void );
	void SetYawSpeed( void );
	int ISoundMask( void );
	void BarneyFirePistol( void );
	void AlertSound( void );
	int Classify( void );
	void HandleAnimEvent( MonsterEvent_t *pEvent );

	void RunTask( Task_t *pTask );
	void StartTask( Task_t *pTask );
	void PrescheduleThink( void );
	virtual int ObjectCaps( void ) { return CTalkMonster :: ObjectCaps() | FCAP_IMPULSE_USE; }
	int TakeDamage( entvars_t* pevInflictor, entvars_t* pevAttacker, float flDamage, int bitsDamageType);
	BOOL CheckRangeAttack1( float flDot, float flDist );

	void DeclineFollowing( void );

	// Override these to set behavior
	Schedule_t *GetScheduleOfType( int Type );
	Schedule_t *GetSchedule( void );
	MONSTERSTATE GetIdealState( void );

	void DeathSound( void );
	void PainSound( void );

	void TalkInit( void );

	void TraceAttack( entvars_t *pevAttacker, float flDamage, Vector vecDir, TraceResult *ptr, int bitsDamageType);
	void Killed( entvars_t *pevAttacker, int iGib );

	void AlertNearbyBarneys( CBaseEntity *pEnemy, float flRadius );
	int CountNearbyBarneys( float flRadius, CBaseEntity **ppNearest = NULL );
	int CountNearbyEnemies( const Vector &vecPos, float flRadius, const char *pszOnlyClass = NULL );
	CBaseEntity *FindHealthyPlayer( float flMaxDist );
	void TryDropMedkitForPlayer( void );
	void CancelHealDance( void );

	virtual int Save( CSave &save );
	virtual int Restore( CRestore &restore );
	static TYPEDESCRIPTION m_SaveData[];

	BOOL m_fGunDrawn;
	float m_painTime;
	float m_checkAttackTime;
	BOOL m_lastAttackCheck;

	float m_flPlayerDamage;
	int m_iFriendlyHits;
	BOOL m_bHealingDance;
	float m_flHealEndTime;
	float m_flNextHealTick;
	float m_flNextHealTry;
	float m_flNextMedkitTime;
	float m_flNextBanterTime;
	float m_flNextAllyAlert;
	float m_flNextProtectTime;
	float m_flNextRestHeal;
	float m_flCalmTime;
	float m_flNextTacticalTime;
	Vector m_vecTacticalGoal;

	CUSTOM_SCHEDULES
};

LINK_ENTITY_TO_CLASS( monster_barney, CBarney )

TYPEDESCRIPTION	CBarney::m_SaveData[] =
{
	DEFINE_FIELD( CBarney, m_fGunDrawn, FIELD_BOOLEAN ),
	DEFINE_FIELD( CBarney, m_painTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_checkAttackTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_lastAttackCheck, FIELD_BOOLEAN ),
	DEFINE_FIELD( CBarney, m_flPlayerDamage, FIELD_FLOAT ),
	DEFINE_FIELD( CBarney, m_iFriendlyHits, FIELD_INTEGER ),
	DEFINE_FIELD( CBarney, m_bHealingDance, FIELD_BOOLEAN ),
	DEFINE_FIELD( CBarney, m_flHealEndTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextHealTick, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextHealTry, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextMedkitTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextBanterTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextAllyAlert, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextProtectTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextRestHeal, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flCalmTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_flNextTacticalTime, FIELD_TIME ),
	DEFINE_FIELD( CBarney, m_vecTacticalGoal, FIELD_POSITION_VECTOR ),
};

IMPLEMENT_SAVERESTORE( CBarney, CTalkMonster )

//=========================================================
// AI Schedules Specific to this monster
//=========================================================
Task_t tlBaFollow[] =
{
	{ TASK_MOVE_TO_TARGET_RANGE, (float)128 },
	{ TASK_SET_SCHEDULE, (float)SCHED_TARGET_FACE },
};

Schedule_t slBaFollow[] =
{
	{
		tlBaFollow,
		ARRAYSIZE( tlBaFollow ),
		bits_COND_NEW_ENEMY |
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_PROVOKED,
		bits_SOUND_DANGER,
		"Follow"
	},
};

Task_t tlBarneyEnemyDraw[] =
{
	{ TASK_STOP_MOVING, 0 },
	{ TASK_FACE_ENEMY, 0 },
	{ TASK_PLAY_SEQUENCE_FACE_ENEMY, (float) ACT_ARM },
};

Schedule_t slBarneyEnemyDraw[] =
{
	{
		tlBarneyEnemyDraw,
		ARRAYSIZE( tlBarneyEnemyDraw ),
		0,
		0,
		"Barney Enemy Draw"
	}
};

Task_t tlBaFaceTarget[] =
{
	{ TASK_SET_ACTIVITY, (float)ACT_IDLE },
	{ TASK_FACE_TARGET, (float)0 },
	{ TASK_SET_ACTIVITY, (float)ACT_IDLE },
	{ TASK_SET_SCHEDULE, (float)SCHED_TARGET_CHASE },
};

Schedule_t slBaFaceTarget[] =
{
	{
		tlBaFaceTarget,
		ARRAYSIZE( tlBaFaceTarget ),
		bits_COND_CLIENT_PUSH |
		bits_COND_NEW_ENEMY |
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_PROVOKED,
		bits_SOUND_DANGER,
		"FaceTarget"
	},
};

Task_t tlIdleBaStand[] =
{
	{ TASK_STOP_MOVING, 0 },
	{ TASK_SET_ACTIVITY, (float)ACT_IDLE },
	{ TASK_WAIT, (float)2 },
	{ TASK_TLK_HEADRESET, (float)0 },
};

Schedule_t slIdleBaStand[] =
{
	{
		tlIdleBaStand,
		ARRAYSIZE( tlIdleBaStand ),
		bits_COND_NEW_ENEMY |
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_SMELL |
		bits_COND_PROVOKED,
		bits_SOUND_COMBAT |
		bits_SOUND_WORLD |
		bits_SOUND_DANGER |
		bits_SOUND_MEAT |
		bits_SOUND_CARCASS |
		bits_SOUND_GARBAGE,
		"IdleStand"
	},
};

Task_t tlBaMoveToTactical[] =
{
	{ TASK_STOP_MOVING, 0 },
	{ TASK_BA_MOVE_TO_TACTICAL, 0 },
	{ TASK_RUN_PATH, 0 },
	{ TASK_WAIT_FOR_MOVEMENT, 0 },
	{ TASK_FACE_ENEMY, 0 },
};

Schedule_t slBaMoveToTactical[] =
{
	{
		tlBaMoveToTactical,
		ARRAYSIZE( tlBaMoveToTactical ),
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_PROVOKED,
		bits_SOUND_DANGER,
		"BarneyTacticalMove"
	},
};

Task_t tlBaHealDance[] =
{
	{ TASK_STOP_MOVING, 0 },
	{ TASK_BA_HEAL_DANCE, 0 },
};

Schedule_t slBaHealDance[] =
{
	{
		tlBaHealDance,
		ARRAYSIZE( tlBaHealDance ),
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_PROVOKED,
		bits_SOUND_DANGER,
		"BarneyHealDance"
	},
};

Task_t tlBaFlank[] =
{
	{ TASK_STOP_MOVING, 0 },
	{ TASK_FIND_LATERAL_COVER_FROM_ENEMY, 0 },
	{ TASK_RUN_PATH, 0 },
	{ TASK_WAIT_FOR_MOVEMENT, 0 },
	{ TASK_FACE_ENEMY, 0 },
};

Schedule_t slBaFlank[] =
{
	{
		tlBaFlank,
		ARRAYSIZE( tlBaFlank ),
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_PROVOKED,
		bits_SOUND_DANGER,
		"BarneyFlank"
	},
};

Task_t tlBaRetreatCover[] =
{
	{ TASK_STOP_MOVING, 0 },
	{ TASK_FIND_FAR_NODE_COVER_FROM_ENEMY, (float)384 },
	{ TASK_RUN_PATH, 0 },
	{ TASK_WAIT_FOR_MOVEMENT, 0 },
	{ TASK_FACE_ENEMY, 0 },
};

Schedule_t slBaRetreatCover[] =
{
	{
		tlBaRetreatCover,
		ARRAYSIZE( tlBaRetreatCover ),
		bits_COND_LIGHT_DAMAGE |
		bits_COND_HEAVY_DAMAGE |
		bits_COND_HEAR_SOUND |
		bits_COND_PROVOKED,
		bits_SOUND_DANGER,
		"BarneyRetreatCover"
	},
};

DEFINE_CUSTOM_SCHEDULES( CBarney )
{
	slBaFollow,
	slBarneyEnemyDraw,
	slBaFaceTarget,
	slIdleBaStand,
	slBaMoveToTactical,
	slBaHealDance,
	slBaFlank,
	slBaRetreatCover,
};

IMPLEMENT_CUSTOM_SCHEDULES( CBarney, CTalkMonster )

void CBarney::CancelHealDance( void )
{
	if( m_bHealingDance )
	{
		m_bHealingDance = FALSE;
		m_flHealEndTime = 0.0f;
		m_flNextHealTry = gpGlobals->time + 3.0f;
		SetActivity( ACT_IDLE );
	}
}

void CBarney::AlertNearbyBarneys( CBaseEntity *pEnemy, float flRadius )
{
	if( !pEnemy || !pEnemy->IsAlive() || pEnemy->IsPlayer() )
		return;
	if( gpGlobals->time < m_flNextAllyAlert )
		return;
	m_flNextAllyAlert = gpGlobals->time + 1.5f;

	CBaseEntity *pEnt = NULL;
	while( ( pEnt = UTIL_FindEntityInSphere( pEnt, pev->origin, flRadius ) ) != NULL )
	{
		if( pEnt == this || !pEnt->IsAlive() )
			continue;
		if( !FClassnameIs( pEnt->pev, "monster_barney" ) )
			continue;

		CBarney *pAlly = (CBarney *)pEnt;
		if( pAlly->m_MonsterState == MONSTERSTATE_SCRIPT || pAlly->m_MonsterState == MONSTERSTATE_PRONE )
			continue;
		if( pAlly->m_hEnemy == 0 || !pAlly->m_hEnemy->IsAlive() )
		{
			pAlly->CancelHealDance();
			pAlly->m_hEnemy = pEnemy;
			pAlly->m_vecEnemyLKP = pEnemy->pev->origin;
			pAlly->SetConditions( bits_COND_NEW_ENEMY );
			if( pAlly->m_MonsterState != MONSTERSTATE_COMBAT )
				pAlly->SetState( MONSTERSTATE_COMBAT );
		}
	}
}

int CBarney::CountNearbyBarneys( float flRadius, CBaseEntity **ppNearest )
{
	int iCount = 0;
	float flBestDist = flRadius + 1.0f;
	if( ppNearest )
		*ppNearest = NULL;

	CBaseEntity *pEnt = NULL;
	while( ( pEnt = UTIL_FindEntityInSphere( pEnt, pev->origin, flRadius ) ) != NULL )
	{
		if( pEnt == this || !pEnt->IsAlive() )
			continue;
		if( !FClassnameIs( pEnt->pev, "monster_barney" ) )
			continue;

		iCount++;
		float flDist = ( pEnt->pev->origin - pev->origin ).Length();
		if( ppNearest && flDist < flBestDist )
		{
			flBestDist = flDist;
			*ppNearest = pEnt;
		}
	}
	return iCount;
}

int CBarney::CountNearbyEnemies( const Vector &vecPos, float flRadius, const char *pszOnlyClass )
{
	int iCount = 0;
	CBaseEntity *pEnt = NULL;
	while( ( pEnt = UTIL_FindEntityInSphere( pEnt, vecPos, flRadius ) ) != NULL )
	{
		if( pEnt == this || !pEnt->IsAlive() )
			continue;
		if( !( pEnt->pev->flags & FL_MONSTER ) )
			continue;
		if( IRelationship( pEnt ) <= R_NO )
			continue;
		if( pszOnlyClass && !FClassnameIs( pEnt->pev, pszOnlyClass ) )
			continue;
		iCount++;
	}
	return iCount;
}

CBaseEntity *CBarney::FindHealthyPlayer( float flMaxDist )
{
	CBaseEntity *pBest = NULL;
	float flBestDist = flMaxDist + 1.0f;
	for( int i = 1; i <= gpGlobals->maxClients; i++ )
	{
		CBaseEntity *pPlr = UTIL_PlayerByIndex( i );
		if( !pPlr || !pPlr->IsAlive() )
			continue;
		float flDist = ( pPlr->pev->origin - pev->origin ).Length();
		if( flDist < flBestDist )
		{
			flBestDist = flDist;
			pBest = pPlr;
		}
	}
	return pBest;
}

void CBarney::TryDropMedkitForPlayer( void )
{
	if( gpGlobals->time < m_flNextMedkitTime )
		return;

	CBaseEntity *pPlr = FindHealthyPlayer( 900.0f );
	if( !pPlr )
		return;

	float flPlrMax = ( pPlr->pev->max_health > 0.0f ) ? pPlr->pev->max_health : 100.0f;
	if( pPlr->pev->health >= flPlrMax - 5.0f )
		return;

	UTIL_MakeVectors( pev->angles );
	Vector vecDrop = pev->origin + gpGlobals->v_forward * 28.0f + Vector( 0, 0, 24.0f );
	CBaseEntity *pKit = CBaseEntity::Create( "item_healthkit", vecDrop, pev->angles, edict() );
	if( pKit )
	{
		pKit->pev->velocity = gpGlobals->v_forward * 140.0f + Vector( 0, 0, 120.0f );
		m_flNextMedkitTime = gpGlobals->time + 16.0f;
		if( FOkToSpeak() )
			PlaySentence( "BA_CUREA", 3, VOL_NORM, ATTN_NORM );
	}
}

void CBarney::StartTask( Task_t *pTask )
{
	switch( pTask->iTask )
	{
	case TASK_BA_MOVE_TO_TACTICAL:
		{
			if( BuildRoute( m_vecTacticalGoal, bits_MF_TO_LOCATION, NULL ) )
			{
				TaskComplete();
			}
			else
			{
				m_flNextTacticalTime = gpGlobals->time + 3.0f;
				TaskFail();
			}
		}
		break;
	case TASK_BA_HEAL_DANCE:
		{
			m_flNextHealTry = gpGlobals->time + 5.0f;
			int iSeq = LookupSequence( "idle3" );
			if( iSeq == -1 )
			{
				TaskFail();
				return;
			}
			m_bHealingDance = TRUE;
			pev->sequence = iSeq;
			pev->frame = 0.0f;
			ResetSequenceInfo();
			m_flHealEndTime = gpGlobals->time + 4.5f;
			m_flNextHealTick = gpGlobals->time + 0.6f;
		}
		break;
	default:
		CTalkMonster::StartTask( pTask );
		break;
	}
}

void CBarney::RunTask( Task_t *pTask )
{
	switch( pTask->iTask )
	{
	case TASK_BA_HEAL_DANCE:
		{
			float flMaxHP = ( pev->max_health > 0.0f ) ? pev->max_health : gSkillData.barneyHealth;

			// Si un enemigo se acerca demasiado durante el baile, cancelar para defenderse o huir
			if( m_hEnemy != 0 && m_hEnemy->IsAlive() )
			{
				float flDist = ( m_hEnemy->pev->origin - pev->origin ).Length();
				if( flDist < 220.0f && HasConditions( bits_COND_SEE_ENEMY ) )
				{
					CancelHealDance();
					TaskFail();
					return;
				}
			}

			if( gpGlobals->time >= m_flNextHealTick )
			{
				m_flNextHealTick = gpGlobals->time + 0.7f;
				pev->health = Q_min( flMaxHP, pev->health + 12.0f );
			}

			if( pev->health >= flMaxHP || gpGlobals->time >= m_flHealEndTime )
			{
				CancelHealDance();
				TaskComplete();
			}
		}
		break;
	case TASK_RANGE_ATTACK1:
		if( m_hEnemy != 0 && ( m_hEnemy->IsPlayer() ) )
		{
			pev->framerate = 1.5;
		}
		CTalkMonster::RunTask( pTask );
		break;
	default:
		CTalkMonster::RunTask( pTask );
		break;
	}
}

void CBarney::PrescheduleThink( void )
{
	CTalkMonster::PrescheduleThink();

	if( !IsAlive() || m_MonsterState == MONSTERSTATE_SCRIPT || m_MonsterState == MONSTERSTATE_PRONE )
		return;

	// Mas conversacion entre Barneys cuando estan cerca
	if( m_MonsterState == MONSTERSTATE_IDLE || m_MonsterState == MONSTERSTATE_ALERT )
	{
		if( gpGlobals->time >= m_flNextBanterTime && FOkToSpeak() )
		{
			CBaseEntity *pAlly = NULL;
			if( CountNearbyBarneys( 360.0f, &pAlly ) > 0 && pAlly != NULL )
			{
				m_flNextBanterTime = gpGlobals->time + RANDOM_FLOAT( 10.0f, 18.0f );
				if( RANDOM_LONG( 0, 1 ) == 0 )
					PlaySentence( "BA_QUESTION", 4, VOL_NORM, ATTN_IDLE );
				else
					PlaySentence( "BA_IDLE", 4, VOL_NORM, ATTN_IDLE );
			}
			else
			{
				m_flNextBanterTime = gpGlobals->time + 5.0f;
			}
		}

		// Si otro Barney cercano esta peleando o hay enemigo cerca, salir de tieso y ayudar (SIN auto-seguir al jugador)
		if( m_hEnemy == 0 )
		{
			CBaseEntity *pHelpEnemy = NULL;
			CBaseEntity *pScan = NULL;
			while( ( pScan = UTIL_FindEntityInSphere( pScan, pev->origin, 1200.0f ) ) != NULL )
			{
				if( pScan == this || !pScan->IsAlive() )
					continue;
				if( FClassnameIs( pScan->pev, "monster_barney" ) )
				{
					CBarney *pAlly = (CBarney *)pScan;
					if( pAlly->m_hEnemy != 0 && pAlly->m_hEnemy->IsAlive() && !pAlly->m_hEnemy->IsPlayer() )
					{
						pHelpEnemy = pAlly->m_hEnemy;
						break;
					}
				}
				else if( ( pScan->pev->flags & FL_MONSTER ) && IRelationship( pScan ) > R_NO && ( pScan->pev->origin - pev->origin ).Length() < 460.0f )
				{
					pHelpEnemy = pScan;
				}
			}

			if( pHelpEnemy != NULL )
			{
				CancelHealDance();
				m_hEnemy = pHelpEnemy;
				m_vecEnemyLKP = pHelpEnemy->pev->origin;
				SetConditions( bits_COND_NEW_ENEMY );
				SetState( MONSTERSTATE_COMBAT );
				m_flCalmTime = gpGlobals->time;
			}
			else if( CountNearbyEnemies( pev->origin, 900.0f ) == 0 )
			{
				// Sin peligro: descansar, guardar arma y recuperar energia poco a poco
				if( m_flCalmTime <= 0.0f )
					m_flCalmTime = gpGlobals->time;
				if( ( gpGlobals->time - m_flCalmTime ) >= 4.0f )
				{
					if( m_fGunDrawn && pev->body == BARNEY_BODY_GUNDRAWN )
					{
						m_fGunDrawn = FALSE;
						pev->body = BARNEY_BODY_GUNHOLSTERED;
					}
					if( gpGlobals->time >= m_flNextRestHeal )
					{
						float flMaxHP = ( pev->max_health > 0.0f ) ? pev->max_health : gSkillData.barneyHealth;
						if( pev->health < flMaxHP )
							pev->health = Q_min( flMaxHP, pev->health + 2.0f );
						m_flNextRestHeal = gpGlobals->time + 2.0f;
					}
				}
			}
			else
			{
				m_flCalmTime = gpGlobals->time;
			}
		}
	}
}

int CBarney::ISoundMask( void )
{
	return bits_SOUND_WORLD |
			bits_SOUND_COMBAT |
			bits_SOUND_CARCASS |
			bits_SOUND_MEAT |
			bits_SOUND_GARBAGE |
			bits_SOUND_DANGER |
			bits_SOUND_PLAYER;
}

int CBarney::Classify( void )
{
	return CLASS_PLAYER_ALLY;
}

void CBarney::AlertSound( void )
{
	if( m_hEnemy != 0 )
	{
		if( FOkToSpeak() )
		{
			PlaySentence( "BA_ATTACK", RANDOM_FLOAT( 2.8f, 3.2f ), VOL_NORM, ATTN_IDLE );
		}
		AlertNearbyBarneys( m_hEnemy, 1200.0f );
	}
}

void CBarney::SetYawSpeed( void )
{
	int ys = 70;

	switch( m_Activity )
	{
	case ACT_IDLE:
		ys = 70;
		break;
	case ACT_WALK:
		ys = 70;
		break;
	case ACT_RUN:
		ys = 90;
		break;
	default:
		ys = 70;
		break;
	}

	pev->yaw_speed = ys;
}

BOOL CBarney::CheckRangeAttack1( float flDot, float flDist )
{
	if( flDist <= 1024.0f && flDot >= 0.5f )
	{
		if( gpGlobals->time > m_checkAttackTime )
		{
			TraceResult tr;

			Vector shootOrigin = pev->origin + Vector( 0.0f, 0.0f, 55.0f );
			CBaseEntity *pEnemy = m_hEnemy;
			Vector shootTarget = ( ( pEnemy->BodyTarget( shootOrigin ) - pEnemy->pev->origin ) + m_vecEnemyLKP );
			UTIL_TraceLine( shootOrigin, shootTarget, dont_ignore_monsters, ENT( pev ), &tr );
			m_checkAttackTime = gpGlobals->time + 0.8f;
			if( tr.flFraction == 1.0f || ( tr.pHit != NULL && CBaseEntity::Instance( tr.pHit ) == pEnemy ) )
				m_lastAttackCheck = TRUE;
			else
				m_lastAttackCheck = FALSE;
			m_checkAttackTime = gpGlobals->time + 1.0f;
		}
		return m_lastAttackCheck;
	}
	return FALSE;
}

void CBarney::BarneyFirePistol( void )
{
	Vector vecShootOrigin;

	UTIL_MakeVectors( pev->angles );
	vecShootOrigin = pev->origin + Vector( 0, 0, 55 );
	Vector vecShootDir = ShootAtEnemy( vecShootOrigin );

	Vector angDir = UTIL_VecToAngles( vecShootDir );
	SetBlending( 0, angDir.x );
	pev->effects = EF_MUZZLEFLASH;

	FireBullets( 1, vecShootOrigin, vecShootDir, VECTOR_CONE_2DEGREES, 1024, BULLET_MONSTER_9MM );

	int pitchShift = RANDOM_LONG( 0, 20 );
	if( pitchShift > 10 )
		pitchShift = 0;
	else
		pitchShift -= 5;
	EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, "barney/ba_attack2.wav", 1.0f, ATTN_NORM, 0, 100 + pitchShift );

	CSoundEnt::InsertSound( bits_SOUND_COMBAT, pev->origin, 512, 0.4f );

	// Avisar a otros Barneys cercanos para venir a ayudar
	if( m_hEnemy != 0 )
		AlertNearbyBarneys( m_hEnemy, 1200.0f );

	m_cAmmoLoaded--;
}

void CBarney::HandleAnimEvent( MonsterEvent_t *pEvent )
{
	switch( pEvent->event )
	{
	case BARNEY_AE_SHOOT:
		BarneyFirePistol();
		break;
	case BARNEY_AE_DRAW:
		pev->body = BARNEY_BODY_GUNDRAWN;
		m_fGunDrawn = TRUE;
		break;
	case BARNEY_AE_HOLSTER:
		pev->body = BARNEY_BODY_GUNHOLSTERED;
		m_fGunDrawn = FALSE;
		break;
	default:
		CTalkMonster::HandleAnimEvent( pEvent );
	}
}

void CBarney::Spawn()
{
	Precache();

	SET_MODEL( ENT( pev ), "models/barney.mdl" );
	UTIL_SetSize( pev, VEC_HUMAN_HULL_MIN, VEC_HUMAN_HULL_MAX );

	pev->solid = SOLID_SLIDEBOX;
	pev->movetype = MOVETYPE_STEP;
	m_bloodColor = BLOOD_COLOR_RED;
	pev->health = gSkillData.barneyHealth;
	pev->max_health = pev->health;
	pev->view_ofs = Vector( 0.0f, 0.0f, 50.0f );
	m_flFieldOfView = VIEW_FIELD_WIDE;
	m_MonsterState = MONSTERSTATE_NONE;

	pev->body = 0;
	m_fGunDrawn = FALSE;
	m_iFriendlyHits = 0;
	m_bHealingDance = FALSE;
	m_flHealEndTime = 0.0f;
	m_flNextHealTick = 0.0f;
	m_flNextHealTry = 0.0f;
	m_flNextMedkitTime = 0.0f;
	m_flNextBanterTime = gpGlobals->time + RANDOM_FLOAT( 4.0f, 9.0f );
	m_flNextAllyAlert = 0.0f;
	m_flNextProtectTime = 0.0f;
	m_flNextRestHeal = 0.0f;
	m_flCalmTime = gpGlobals->time;
	m_flNextTacticalTime = 0.0f;
	m_vecTacticalGoal = pev->origin;

	m_afCapability = bits_CAP_HEAR | bits_CAP_TURN_HEAD | bits_CAP_DOORS_GROUP;

	MonsterInit();
	SetUse( &CTalkMonster::FollowerUse );
}

void CBarney::Precache()
{
	PRECACHE_MODEL( "models/barney.mdl" );

	PRECACHE_SOUND( "barney/ba_attack1.wav" );
	PRECACHE_SOUND( "barney/ba_attack2.wav" );

	PRECACHE_SOUND( "barney/ba_pain1.wav" );
	PRECACHE_SOUND( "barney/ba_pain2.wav" );
	PRECACHE_SOUND( "barney/ba_pain3.wav" );

	PRECACHE_SOUND( "barney/ba_die1.wav" );
	PRECACHE_SOUND( "barney/ba_die2.wav" );
	PRECACHE_SOUND( "barney/ba_die3.wav" );

	UTIL_PrecacheOther( "item_healthkit" );

	TalkInit();
	CTalkMonster::Precache();
}

void CBarney::TalkInit()
{
	CTalkMonster::TalkInit();

	m_szGrp[TLK_ANSWER] = "BA_ANSWER";
	m_szGrp[TLK_QUESTION] = "BA_QUESTION";
	m_szGrp[TLK_IDLE] = "BA_IDLE";
	m_szGrp[TLK_STARE] = "BA_STARE";
	m_szGrp[TLK_USE] = "BA_OK";
	m_szGrp[TLK_UNUSE] = "BA_WAIT";
	m_szGrp[TLK_STOP] = "BA_STOP";

	m_szGrp[TLK_NOSHOOT] = "BA_SCARED";
	m_szGrp[TLK_HELLO] = "BA_HELLO";

	m_szGrp[TLK_PLHURT1] = "!BA_CUREA";
	m_szGrp[TLK_PLHURT2] = "!BA_CUREB";
	m_szGrp[TLK_PLHURT3] = "!BA_CUREC";

	m_szGrp[TLK_PHELLO] = NULL;
	m_szGrp[TLK_PIDLE] = NULL;
	m_szGrp[TLK_PQUESTION] = "BA_PQUEST";

	m_szGrp[TLK_SMELL] = "BA_SMELL";

	m_szGrp[TLK_WOUND] = "BA_WOUND";
	m_szGrp[TLK_MORTAL] = "BA_MORTAL";

	m_voicePitch = 100;
}

static BOOL IsFacing( entvars_t *pevTest, const Vector &reference )
{
	Vector vecDir = reference - pevTest->origin;
	vecDir.z = 0.0f;
	vecDir = vecDir.Normalize();
	Vector forward, angle;
	angle = pevTest->v_angle;
	angle.x = 0.0f;
	UTIL_MakeVectorsPrivate( angle, forward, NULL, NULL );

	if( DotProduct( forward, vecDir ) > 0.96f )
	{
		return TRUE;
	}
	return FALSE;
}

int CBarney::TakeDamage( entvars_t *pevInflictor, entvars_t *pevAttacker, float flDamage, int bitsDamageType )
{
	// Si estaba curandose con idle3, cancelar al instante para escapar o pelear
	if( m_bHealingDance )
	{
		CancelHealDance();
	}

	int ret = CTalkMonster::TakeDamage( pevInflictor, pevAttacker, flDamage, bitsDamageType );
	if( !IsAlive() || pev->deadflag == DEAD_DYING )
		return ret;

	// Con poca vida pedir ayuda a otros Barneys cercanos
	float flMaxHP = ( pev->max_health > 0.0f ) ? pev->max_health : gSkillData.barneyHealth;
	if( pev->health <= flMaxHP * 0.42f && !( pevAttacker && ( pevAttacker->flags & FL_CLIENT ) ) )
	{
		if( FOkToSpeak() )
			PlaySentence( "BA_WOUND", 4, VOL_NORM, ATTN_NORM );
		if( m_hEnemy != 0 )
			AlertNearbyBarneys( m_hEnemy, 900.0f );
	}

	if( m_MonsterState != MONSTERSTATE_PRONE && pevAttacker && ( pevAttacker->flags & FL_CLIENT ) )
	{
		m_flPlayerDamage += flDamage;
		m_iFriendlyHits++;

		// Fuego amigo accidental: primero avisa "cuidado"; solo si insistes se pone hostil
		if( m_hEnemy == 0 )
		{
			if( m_iFriendlyHits >= 2 || ( ( m_afMemory & bits_MEMORY_SUSPICIOUS ) && IsFacing( pevAttacker, pev->origin ) && m_flPlayerDamage >= 25.0f ) )
			{
				PlaySentence( "BA_MAD", 4, VOL_NORM, ATTN_NORM );
				Remember( bits_MEMORY_PROVOKED );
				StopFollowing( TRUE );
			}
			else
			{
				PlaySentence( "BA_SHOT", 4, VOL_NORM, ATTN_NORM );
				Remember( bits_MEMORY_SUSPICIOUS );
			}
		}
		else if( !( m_hEnemy->IsPlayer() ) && pev->deadflag == DEAD_NO )
		{
			if( m_iFriendlyHits >= 3 && m_flPlayerDamage >= 45.0f )
			{
				PlaySentence( "BA_MAD", 4, VOL_NORM, ATTN_NORM );
				Remember( bits_MEMORY_PROVOKED );
				StopFollowing( TRUE );
			}
			else
			{
				PlaySentence( "BA_SHOT", 4, VOL_NORM, ATTN_NORM );
			}
		}
	}

	return ret;
}

void CBarney::PainSound( void )
{
	if( gpGlobals->time < m_painTime )
		return;

	m_painTime = gpGlobals->time + RANDOM_FLOAT( 0.5f, 0.75f );

	switch( RANDOM_LONG( 0, 2 ) )
	{
	case 0:
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, "barney/ba_pain1.wav", 1.0f, ATTN_NORM, 0, GetVoicePitch() );
		break;
	case 1:
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, "barney/ba_pain2.wav", 1.0f, ATTN_NORM, 0, GetVoicePitch() );
		break;
	case 2:
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, "barney/ba_pain3.wav", 1.0f, ATTN_NORM, 0, GetVoicePitch() );
		break;
	}
}

void CBarney::DeathSound( void )
{
	switch( RANDOM_LONG( 0, 2 ) )
	{
	case 0:
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, "barney/ba_die1.wav", 1.0f, ATTN_NORM, 0, GetVoicePitch() );
		break;
	case 1:
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, "barney/ba_die2.wav", 1.0f, ATTN_NORM, 0, GetVoicePitch() );
		break;
	case 2:
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, "barney/ba_die3.wav", 1, ATTN_NORM, 0, GetVoicePitch() );
		break;
	}
}

void CBarney::TraceAttack( entvars_t *pevAttacker, float flDamage, Vector vecDir, TraceResult *ptr, int bitsDamageType )
{
	switch( ptr->iHitgroup )
	{
	case HITGROUP_CHEST:
	case HITGROUP_STOMACH:
		// Chaleco metalico: resiste balas, golpes de HECU normal y garras de zombi (no Alien Grunt)
		{
			CBaseEntity *pAttEnt = pevAttacker ? CBaseEntity::Instance( pevAttacker ) : NULL;
			BOOL bIsAGrunt = ( pAttEnt && FClassnameIs( pAttEnt->pev, "monster_alien_grunt" ) );
			if( bitsDamageType & ( DMG_SHOCK | DMG_ENERGYBEAM ) )
			{
				flDamage = flDamage * 0.75f;
			}
			else if( bIsAGrunt && ( bitsDamageType & ( DMG_SLASH | DMG_CLUB ) ) )
			{
				// Golpe de Alien Grunt si atraviesa el chaleco
			}
			else if( bitsDamageType & ( DMG_BULLET | DMG_SLASH | DMG_CLUB | DMG_BLAST ) )
			{
				flDamage = flDamage * 0.18f;
				if( bitsDamageType & ( DMG_BULLET | DMG_CLUB ) )
					UTIL_Ricochet( ptr->vecEndPos, 0.7f );
			}
		}
		break;
	case HITGROUP_HEAD:
	case 10:
		// Bala directa a la cabeza: mortal por ser humano
		if( bitsDamageType & DMG_BULLET )
		{
			flDamage = Q_max( flDamage * 4.0f, pev->health + 25.0f );
		}
		else if( ptr->iHitgroup == 10 && ( bitsDamageType & ( DMG_SLASH | DMG_CLUB ) ) )
		{
			flDamage -= 12.0f;
			if( flDamage <= 0.0f )
			{
				UTIL_Ricochet( ptr->vecEndPos, 1.0f );
				flDamage = 0.01f;
			}
		}
		ptr->iHitgroup = HITGROUP_HEAD;
		break;
	}

	CTalkMonster::TraceAttack( pevAttacker, flDamage, vecDir, ptr, bitsDamageType );
}

void CBarney::Killed( entvars_t *pevAttacker, int iGib )
{
	m_bHealingDance = FALSE;
	if( pev->body < BARNEY_BODY_GUNGONE )
	{
		Vector vecGunPos;
		Vector vecGunAngles;

		pev->body = BARNEY_BODY_GUNGONE;
		GetAttachment( 0, vecGunPos, vecGunAngles );
		DropItem( "weapon_9mmhandgun", vecGunPos, vecGunAngles );
	}

	SetUse( NULL );
	CTalkMonster::Killed( pevAttacker, iGib );
}

Schedule_t *CBarney::GetScheduleOfType( int Type )
{
	Schedule_t *psched;

	switch( Type )
	{
	case SCHED_BA_MOVE_TO_TACTICAL:
		return slBaMoveToTactical;
	case SCHED_BA_HEAL_DANCE:
		return slBaHealDance;
	case SCHED_BA_FLANK:
		return slBaFlank;
	case SCHED_BA_RETREAT_COVER:
		return slBaRetreatCover;
	case SCHED_ARM_WEAPON:
		if( m_hEnemy != 0 )
		{
			return slBarneyEnemyDraw;
		}
		break;
	case SCHED_TARGET_FACE:
		psched = CTalkMonster::GetScheduleOfType( Type );
		if( psched == slIdleStand )
			return slBaFaceTarget;
		else
			return psched;
	case SCHED_TARGET_CHASE:
		return slBaFollow;
	case SCHED_IDLE_STAND:
		psched = CTalkMonster::GetScheduleOfType( Type );
		if( psched == slIdleStand )
			return slIdleBaStand;
		else
			return psched;
	}

	return CTalkMonster::GetScheduleOfType( Type );
}

Schedule_t *CBarney::GetSchedule( void )
{
	if( HasConditions( bits_COND_HEAR_SOUND ) )
	{
		CSound *pSound = PBestSound();
		ASSERT( pSound != NULL );
		if( pSound )
		{
			if( pSound->m_iType & bits_SOUND_DANGER )
			{
				CancelHealDance();
				return GetScheduleOfType( SCHED_TAKE_COVER_FROM_BEST_SOUND );
			}
		}
	}

	if( HasConditions( bits_COND_ENEMY_DEAD ) )
	{
		if( FOkToSpeak() )
			PlaySentence( "BA_KILL", 4, VOL_NORM, ATTN_NORM );
		TryDropMedkitForPlayer();
	}

	float flMaxHP = ( pev->max_health > 0.0f ) ? pev->max_health : gSkillData.barneyHealth;
	BOOL bLowHP = ( pev->health <= flMaxHP * 0.42f );

	switch( m_MonsterState )
	{
	case MONSTERSTATE_COMBAT:
		{
			if( HasConditions( bits_COND_ENEMY_DEAD ) )
			{
				return CBaseMonster::GetSchedule();
			}

			if( HasConditions( bits_COND_NEW_ENEMY ) && HasConditions( bits_COND_LIGHT_DAMAGE ) )
				return GetScheduleOfType( SCHED_SMALL_FLINCH );

			if( !m_fGunDrawn )
				return GetScheduleOfType( SCHED_ARM_WEAPON );

			CBaseEntity *pEnemy = m_hEnemy;
			CBaseEntity *pPlr = FindHealthyPlayer( 900.0f );
			BOOL bPlrLowHP = ( pPlr != NULL && pPlr->pev->health <= 40.0f );
			CBaseEntity *pNearAlly = NULL;
			int iAllies = CountNearbyBarneys( 520.0f, &pNearAlly );

			// Si el jugador tiene poca vida, Barney se interpone para recibir el fuego
			if( bPlrLowHP && pEnemy && gpGlobals->time >= m_flNextProtectTime && gpGlobals->time >= m_flNextTacticalTime )
			{
				Vector vecDir = pEnemy->pev->origin - pPlr->pev->origin;
				vecDir.z = 0.0f;
				if( vecDir.Length() > 1.0f )
				{
					m_vecTacticalGoal = pPlr->pev->origin + vecDir.Normalize() * 72.0f;
					m_flNextProtectTime = gpGlobals->time + 2.5f;
					if( ( m_vecTacticalGoal - pev->origin ).Length() > 90.0f )
					{
						m_flNextTacticalTime = gpGlobals->time + 2.5f;
						return GetScheduleOfType( SCHED_BA_MOVE_TO_TACTICAL );
					}
				}
			}

			// Frente a Alien Grunts: mantener distancia o huir si son varios
			if( pEnemy && FClassnameIs( pEnemy->pev, "monster_alien_grunt" ) )
			{
				int iAGrunts = CountNearbyEnemies( pev->origin, 900.0f, "monster_alien_grunt" );
				float flDistAG = ( pEnemy->pev->origin - pev->origin ).Length();
				if( iAGrunts >= 2 )
				{
					if( pPlr && !bPlrLowHP && gpGlobals->time >= m_flNextTacticalTime && ( pPlr->pev->origin - pev->origin ).Length() > 140.0f )
					{
						Vector vecAway = pPlr->pev->origin - pEnemy->pev->origin;
						vecAway.z = 0.0f;
						m_vecTacticalGoal = pPlr->pev->origin + ( vecAway.Length() > 1.0f ? vecAway.Normalize() * 80.0f : Vector( 0, 0, 0 ) );
						m_flNextTacticalTime = gpGlobals->time + 2.5f;
						return GetScheduleOfType( SCHED_BA_MOVE_TO_TACTICAL );
					}
					return GetScheduleOfType( SCHED_BA_RETREAT_COVER );
				}
				if( flDistAG < 280.0f )
				{
					return GetScheduleOfType( SCHED_BA_RETREAT_COVER );
				}
			}

			// Poca vida en Barney: ir detras del jugador sano o bailar idle3 para curarse
			if( bLowHP && !bPlrLowHP )
			{
				float flEnemyDist = pEnemy ? ( pEnemy->pev->origin - pev->origin ).Length() : 999.0f;
				if( pPlr && pEnemy && gpGlobals->time >= m_flNextTacticalTime && flEnemyDist < 420.0f && ( pPlr->pev->origin - pev->origin ).Length() > 130.0f )
				{
					Vector vecBehind = pPlr->pev->origin - ( pEnemy->pev->origin - pPlr->pev->origin );
					vecBehind.z = pPlr->pev->origin.z;
					Vector vecDir = vecBehind - pPlr->pev->origin;
					vecDir.z = 0.0f;
					m_vecTacticalGoal = pPlr->pev->origin + ( vecDir.Length() > 1.0f ? vecDir.Normalize() * 85.0f : Vector( 0, 0, 0 ) );
					m_flNextTacticalTime = gpGlobals->time + 2.5f;
					return GetScheduleOfType( SCHED_BA_MOVE_TO_TACTICAL );
				}
				if( flEnemyDist > 260.0f && gpGlobals->time >= m_flNextHealTry )
				{
					return GetScheduleOfType( SCHED_BA_HEAL_DANCE );
				}
			}

			// Enemigo con poca vida: perseguir si no tiene refuerzos; retirarse si llegan refuerzos y Barney esta solo
			if( pEnemy && pEnemy->pev->max_health > 0.0f && pEnemy->pev->health < pEnemy->pev->max_health * 0.45f )
			{
				int iEnemyAllies = CountNearbyEnemies( pEnemy->pev->origin, 420.0f );
				if( iEnemyAllies >= 3 && iAllies == 0 )
				{
					if( pPlr && gpGlobals->time >= m_flNextTacticalTime && ( pPlr->pev->origin - pev->origin ).Length() > 140.0f )
					{
						m_vecTacticalGoal = pPlr->pev->origin;
						m_flNextTacticalTime = gpGlobals->time + 2.5f;
						return GetScheduleOfType( SCHED_BA_MOVE_TO_TACTICAL );
					}
					return GetScheduleOfType( SCHED_BA_RETREAT_COVER );
				}
				if( !HasConditions( bits_COND_CAN_RANGE_ATTACK1 ) )
				{
					return GetScheduleOfType( SCHED_CHASE_ENEMY );
				}
			}

			// Si hay varios Barneys juntos, uno flanquea por otro lado
			if( pNearAlly != NULL && ( pNearAlly->pev->origin - pev->origin ).Length() < 110.0f && RANDOM_LONG( 0, 2 ) == 0 )
			{
				return GetScheduleOfType( SCHED_BA_FLANK );
			}

			// Frente a Houndeye (sobre todo cuando carga onda) o Zombie pegado: apartarse para disparar
			if( pEnemy && pEnemy->IsAlive() )
			{
				float flEDist = ( pEnemy->pev->origin - pev->origin ).Length();
				BOOL bHoundClose = ( FClassnameIs( pEnemy->pev, "monster_houndeye" ) && flEDist < 300.0f );
				BOOL bZombieClose = ( FClassnameIs( pEnemy->pev, "monster_zombie" ) && flEDist < 175.0f );
				if( ( bHoundClose || bZombieClose ) && gpGlobals->time >= m_flNextTacticalTime )
				{
					Vector vecAway = pev->origin - pEnemy->pev->origin;
					vecAway.z = 0.0f;
					if( vecAway.Length() < 1.0f )
					{
						UTIL_MakeVectors( pev->angles );
						vecAway = -gpGlobals->v_forward;
					}
					Vector vecTry = pev->origin + vecAway.Normalize() * ( bHoundClose ? 220.0f : 190.0f );
					TraceResult trBack;
					UTIL_TraceHull( pev->origin, vecTry, dont_ignore_monsters, human_hull, ENT( pev ), &trBack );
					if( trBack.flFraction > 0.35f )
					{
						m_vecTacticalGoal = trBack.vecEndPos;
						m_flNextTacticalTime = gpGlobals->time + 2.5f;
						return GetScheduleOfType( SCHED_BA_MOVE_TO_TACTICAL );
					}
				}
			}

			if( HasConditions( bits_COND_HEAVY_DAMAGE ) )
				return GetScheduleOfType( SCHED_TAKE_COVER_FROM_ENEMY );

			// Nunca quedarse tieso apuntando: disparar si tiene linea o avanzar para ayudar
			if( HasConditions( bits_COND_CAN_RANGE_ATTACK1 ) )
				return GetScheduleOfType( SCHED_RANGE_ATTACK1 );
			if( pEnemy && pEnemy->IsAlive() )
				return GetScheduleOfType( SCHED_CHASE_ENEMY );
		}
		break;
	case MONSTERSTATE_ALERT:
	case MONSTERSTATE_IDLE:
		if( HasConditions( bits_COND_LIGHT_DAMAGE | bits_COND_HEAVY_DAMAGE ) )
		{
			CancelHealDance();
			return GetScheduleOfType( SCHED_SMALL_FLINCH );
		}

		// Si tiene poca vida y esta tranquilo, curarse con idle3
		if( bLowHP && gpGlobals->time >= m_flNextHealTry )
		{
			return GetScheduleOfType( SCHED_BA_HEAL_DANCE );
		}

		// Si escucha disparos o ruidos raros, ir a investigar
		if( HasConditions( bits_COND_HEAR_SOUND ) && !IsFollowing() )
		{
			CSound *pSound = PBestSound();
			if( pSound && ( pSound->m_iType & ( bits_SOUND_COMBAT | bits_SOUND_WORLD ) ) )
			{
				return GetScheduleOfType( SCHED_INVESTIGATE_SOUND );
			}
		}

		if( m_hEnemy == 0 && IsFollowing() )
		{
			if( !m_hTargetEnt->IsAlive() )
			{
				StopFollowing( FALSE );
				break;
			}
			else
			{
				if( HasConditions( bits_COND_CLIENT_PUSH ) )
				{
					return GetScheduleOfType( SCHED_MOVE_AWAY_FOLLOW );
				}
				return GetScheduleOfType( SCHED_TARGET_FACE );
			}
		}

		if( HasConditions( bits_COND_CLIENT_PUSH ) )
		{
			return GetScheduleOfType( SCHED_MOVE_AWAY );
		}

		TrySmellTalk();
		break;
	default:
		break;
	}

	return CTalkMonster::GetSchedule();
}

MONSTERSTATE CBarney::GetIdealState( void )
{
	return CTalkMonster::GetIdealState();
}

void CBarney::DeclineFollowing( void )
{
	PlaySentence( "BA_POK", 2, VOL_NORM, ATTN_NORM );
}

//=========================================================
// DEAD BARNEY PROP
//=========================================================
class CDeadBarney : public CBaseMonster
{
public:
	void Spawn( void );
	int Classify( void ) { return CLASS_PLAYER_ALLY; }

	void KeyValue( KeyValueData *pkvd );

	int m_iPose;
	static const char *m_szPoses[3];
};

const char *CDeadBarney::m_szPoses[] = { "lying_on_back", "lying_on_side", "lying_on_stomach" };

void CDeadBarney::KeyValue( KeyValueData *pkvd )
{
	if( FStrEq( pkvd->szKeyName, "pose" ) )
	{
		m_iPose = atoi( pkvd->szValue );
		pkvd->fHandled = TRUE;
	}
	else
		CBaseMonster::KeyValue( pkvd );
}

LINK_ENTITY_TO_CLASS( monster_barney_dead, CDeadBarney )

void CDeadBarney::Spawn()
{
	PRECACHE_MODEL( "models/barney.mdl" );
	SET_MODEL( ENT( pev ), "models/barney.mdl" );

	pev->effects = 0;
	pev->yaw_speed = 8;
	pev->sequence = 0;
	m_bloodColor = BLOOD_COLOR_RED;

	pev->sequence = LookupSequence( m_szPoses[m_iPose] );
	if( pev->sequence == -1 )
	{
		ALERT( at_console, "Dead barney with bad pose\n" );
	}
	pev->health = 8;

	MonsterInitDead();
}