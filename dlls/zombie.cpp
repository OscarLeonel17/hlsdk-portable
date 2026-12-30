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
// Zombie
//=========================================================

// UNDONE: Don't flinch every time you get hit

#include	"extdll.h"
#include	"util.h"
#include	"cbase.h"
#include	"monsters.h"
#include	"schedule.h"

//=========================================================
// Monster's Anim Events Go Here
//=========================================================
#define	ZOMBIE_AE_ATTACK_RIGHT		0x01
#define	ZOMBIE_AE_ATTACK_LEFT		0x02
#define	ZOMBIE_AE_ATTACK_BOTH		0x03

#define ZOMBIE_FLINCH_DELAY		2		// at most one flinch every n secs

class CZombie : public CBaseMonster
{
public:
	void Spawn( void );
	void Precache( void );
	void SetYawSpeed( void );
	int Classify( void );
	void HandleAnimEvent( MonsterEvent_t *pEvent );
	int IgnoreConditions( void );

	float m_flNextFlinch;
	BOOL  m_bEnraged;
	BOOL  m_bPlayingThriller;
	int   m_iThrillerSeq;
	float m_flThrillerEnd;

	void PrescheduleThink( void );
	void TraceAttack( entvars_t *pevAttacker, float flDamage, Vector vecDir, TraceResult *ptr, int bitsDamageType );
	void TriggerEnrage( void );
	void StartThriller( void );
	void StopThriller( void );

	void PainSound( void );
	void AlertSound( void );
	void IdleSound( void );
	void AttackSound( void );
	void DeathSound( void );

	static const char *pAttackSounds[];
	static const char *pIdleSounds[];
	static const char *pAlertSounds[];
	static const char *pPainSounds[];
	static const char *pAttackHitSounds[];
	static const char *pAttackMissSounds[];

	// No range attacks
	BOOL CheckRangeAttack1( float flDot, float flDist ) { return FALSE; }
	BOOL CheckRangeAttack2( float flDot, float flDist ) { return FALSE; }
	int TakeDamage( entvars_t *pevInflictor, entvars_t *pevAttacker, float flDamage, int bitsDamageType );
};

LINK_ENTITY_TO_CLASS( monster_zombie, CZombie )

const char *CZombie::pAttackHitSounds[] =
{
	"zombie/claw_strike1.wav",
	"zombie/claw_strike2.wav",
	"zombie/claw_strike3.wav",
};

const char *CZombie::pAttackMissSounds[] =
{
	"zombie/claw_miss1.wav",
	"zombie/claw_miss2.wav",
};

const char *CZombie::pAttackSounds[] =
{
	"zombie/zo_attack1.wav",
	"zombie/zo_attack2.wav",
};

const char *CZombie::pIdleSounds[] =
{
	"zombie/zo_idle1.wav",
	"zombie/zo_idle2.wav",
	"zombie/zo_idle3.wav",
	"zombie/zo_idle4.wav",
};

const char *CZombie::pAlertSounds[] =
{
	"zombie/zo_alert10.wav",
	"zombie/zo_alert20.wav",
	"zombie/zo_alert30.wav",
};

const char *CZombie::pPainSounds[] =
{
	"zombie/zo_pain1.wav",
	"zombie/zo_pain2.wav",
};

//=========================================================
// Classify - indicates this monster's place in the 
// relationship table.
//=========================================================
int CZombie::Classify( void )
{
	return	CLASS_ALIEN_MONSTER;
}

//=========================================================
// SetYawSpeed - allows each sequence to have a different
// turn rate associated with it.
//=========================================================
void CZombie::SetYawSpeed( void )
{
	int ys;

	ys = 120;
#if 0
	switch ( m_Activity )
	{
	}
#endif
	pev->yaw_speed = ys;
}

void CZombie::TriggerEnrage( void )
{
	if( m_bEnraged || !IsAlive() )
		return;

	m_bEnraged = TRUE;
	if( !m_bPlayingThriller )
		pev->framerate = 1.75f;

	// CHAN_AUTO para no cortar los demas sonidos del zombie
	EMIT_SOUND_DYN( ENT( pev ), CHAN_AUTO, "zombie/zombie_enrage.wav", 1.0f, ATTN_NORM, 0, PITCH_NORM );
}

void CZombie::StartThriller( void )
{
	if( !IsAlive() || m_bPlayingThriller )
		return;

	if( m_iThrillerSeq < 0 )
		m_iThrillerSeq = LookupSequence( "thriller" );
	if( m_iThrillerSeq < 0 )
		return;

	m_bPlayingThriller = TRUE;
	pev->sequence = m_iThrillerSeq;
	pev->frame = 0;
	ResetSequenceInfo();
	pev->framerate = 1.0f;
	m_MonsterState = MONSTERSTATE_SCRIPT;
	RouteClear();
	m_movementGoal = MOVEGOAL_NONE;
	m_flThrillerEnd = gpGlobals->time + 20.0f;
}

void CZombie::StopThriller( void )
{
	if( !m_bPlayingThriller )
		return;

	m_bPlayingThriller = FALSE;
	if( IsAlive() )
	{
		m_MonsterState = MONSTERSTATE_ALERT;
		m_Activity = ACT_RESET;
		SetActivity( ACT_IDLE );
		pev->framerate = m_bEnraged ? 1.75f : 1.0f;
	}
}

void CZombie::PrescheduleThink( void )
{
	CBaseMonster::PrescheduleThink();

	if( !IsAlive() )
		return;

	if( !m_bEnraged && pev->max_health > 0.0f && pev->health <= pev->max_health * 0.45f )
		TriggerEnrage();

	if( m_bPlayingThriller )
	{
		// Cancela thriller si se mueve o termina la animacion
		if( pev->velocity.Length2D() > 15.0f || m_fSequenceFinished || gpGlobals->time >= m_flThrillerEnd )
		{
			StopThriller();
		}
		else
		{
			pev->sequence = m_iThrillerSeq;
			pev->framerate = 1.0f;
		}
		return;
	}

	if( m_bEnraged )
		pev->framerate = 1.75f;
}

void CZombie::TraceAttack( entvars_t *pevAttacker, float flDamage, Vector vecDir, TraceResult *ptr, int bitsDamageType )
{
	if( m_bPlayingThriller )
		StopThriller();

	// En furia resiste cabeza y cuerpo (excepto fuego, que lo evapora)
	if( m_bEnraged && !( bitsDamageType & DMG_BURN ) && ptr && ( ptr->iHitgroup == HITGROUP_HEAD || ptr->iHitgroup == HITGROUP_CHEST || ptr->iHitgroup == HITGROUP_STOMACH ) )
	{
		flDamage *= 0.45f;
	}

	CBaseMonster::TraceAttack( pevAttacker, flDamage, vecDir, ptr, bitsDamageType );
}

int CZombie::TakeDamage( entvars_t *pevInflictor, entvars_t *pevAttacker, float flDamage, int bitsDamageType )
{
	if( m_bPlayingThriller )
		StopThriller();

	BOOL bIsFire = ( bitsDamageType & DMG_BURN ) != 0;

	if( bIsFire )
	{
		// El fuego lo evapora sin importar su resistencia o agresividad
		flDamage *= 2.5f;
	}
	else
	{
		// Take 30% damage from bullets
		if( bitsDamageType == DMG_BULLET && pevInflictor )
		{
			Vector vecDir = pev->origin - ( pevInflictor->absmin + pevInflictor->absmax ) * 0.5f;
			vecDir = vecDir.Normalize();
			float flForce = DamageForce( flDamage );
			pev->velocity = pev->velocity + vecDir * flForce;
			flDamage *= 0.3f;
		}

		if( m_bEnraged )
			flDamage *= 0.50f;
	}

	// HACK HACK -- until we fix this.
	if( IsAlive() )
		PainSound();

	int iRet = CBaseMonster::TakeDamage( pevInflictor, pevAttacker, flDamage, bitsDamageType );

	if( !m_bEnraged && IsAlive() && pev->max_health > 0.0f && pev->health <= pev->max_health * 0.45f )
		TriggerEnrage();

	return iRet;
}

void CZombie::PainSound( void )
{
	int pitch = 95 + RANDOM_LONG( 0, 9 );

	if( RANDOM_LONG( 0, 5 ) < 2 )
		EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, RANDOM_SOUND_ARRAY( pPainSounds ), 1.0, ATTN_NORM, 0, pitch );
}
void CZombie::DeathSound( void )
{
	switch ( RANDOM_LONG(0,4) )
	{
		case 0: EMIT_SOUND( ENT(pev), CHAN_VOICE, "zombie/zo_death1.wav", 1, ATTN_NORM ); break;
		case 1: EMIT_SOUND( ENT(pev), CHAN_VOICE, "zombie/zo_death2.wav", 1, ATTN_NORM ); break;
		case 2: EMIT_SOUND( ENT(pev), CHAN_VOICE, "zombie/zo_death3.wav", 1, ATTN_NORM ); break;
		case 3: EMIT_SOUND( ENT(pev), CHAN_VOICE, "zombie/zo_death4.wav", 1, ATTN_NORM ); break;
		case 4: EMIT_SOUND( ENT(pev), CHAN_VOICE, "zombie/zo_death5.wav", 1, ATTN_NORM ); break;
	}
}

void CZombie::AlertSound( void )
{
	int pitch = 95 + RANDOM_LONG( 0, 9 );

	EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, RANDOM_SOUND_ARRAY( pAlertSounds ), 1.0, ATTN_NORM, 0, pitch );
}

void CZombie::IdleSound( void )
{
	int pitch = 95 + RANDOM_LONG( 0, 9 );

	// Play a random idle sound
	EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, RANDOM_SOUND_ARRAY( pIdleSounds ), 1.0, ATTN_NORM, 0, pitch );
}

void CZombie::AttackSound( void )
{
	int pitch = 95 + RANDOM_LONG( 0, 9 );

	// Play a random attack sound
	EMIT_SOUND_DYN( ENT( pev ), CHAN_VOICE, RANDOM_SOUND_ARRAY( pAttackSounds ), 1.0, ATTN_NORM, 0, pitch );
}

//=========================================================
// HandleAnimEvent - catches the monster-specific messages
// that occur when tagged animation frames are played.
//=========================================================
void CZombie::HandleAnimEvent( MonsterEvent_t *pEvent )
{
	switch( pEvent->event )
	{
		case ZOMBIE_AE_ATTACK_RIGHT:
		{
			// do stuff for this event.
			//ALERT( at_console, "Slash right!\n" );
			float flDmgR = m_bEnraged ? ( gSkillData.zombieDmgOneSlash * 2.0f ) : gSkillData.zombieDmgOneSlash;
			CBaseEntity *pHurt = CheckTraceHullAttack( 70, flDmgR, DMG_SLASH );
			if( pHurt )
			{
				if( !pHurt->IsAlive() )
					StartThriller();
				if( pHurt->pev->flags & ( FL_MONSTER | FL_CLIENT ) )
				{
					pHurt->pev->punchangle.z = -18;
					pHurt->pev->punchangle.x = 5;
					pHurt->pev->velocity = pHurt->pev->velocity - gpGlobals->v_right * 100;
				}
				// Play a random attack hit sound
				EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, RANDOM_SOUND_ARRAY( pAttackHitSounds ), 1.0, ATTN_NORM, 0, 100 + RANDOM_LONG( -5 , 5 ) );
			}
			else // Play a random attack miss sound
				EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, RANDOM_SOUND_ARRAY( pAttackMissSounds ), 1.0, ATTN_NORM, 0, 100 + RANDOM_LONG( -5, 5 ) );

			if( RANDOM_LONG( 0, 1 ) )
				AttackSound();
		}
		break;
		case ZOMBIE_AE_ATTACK_LEFT:
		{
			// do stuff for this event.
			//ALERT( at_console, "Slash left!\n" );
			float flDmgL = m_bEnraged ? ( gSkillData.zombieDmgOneSlash * 2.0f ) : gSkillData.zombieDmgOneSlash;
			CBaseEntity *pHurt = CheckTraceHullAttack( 70, flDmgL, DMG_SLASH );
			if( pHurt )
			{
				if( !pHurt->IsAlive() )
					StartThriller();
				if( pHurt->pev->flags & ( FL_MONSTER | FL_CLIENT ) )
				{
					pHurt->pev->punchangle.z = 18;
					pHurt->pev->punchangle.x = 5;
					pHurt->pev->velocity = pHurt->pev->velocity + gpGlobals->v_right * 100;
				}
				EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, RANDOM_SOUND_ARRAY( pAttackHitSounds ), 1.0, ATTN_NORM, 0, 100 + RANDOM_LONG( -5, 5 ) );
			}
			else
				EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, RANDOM_SOUND_ARRAY( pAttackMissSounds ), 1.0, ATTN_NORM, 0, 100 + RANDOM_LONG( -5, 5 ) );

			if( RANDOM_LONG( 0, 1 ) )
				AttackSound();
		}
		break;
		case ZOMBIE_AE_ATTACK_BOTH:
		{
			// do stuff for this event.
			float flDmgB = m_bEnraged ? ( gSkillData.zombieDmgBothSlash * 2.0f ) : gSkillData.zombieDmgBothSlash;
			CBaseEntity *pHurt = CheckTraceHullAttack( 70, flDmgB, DMG_SLASH );
			if( pHurt )
			{
				if( !pHurt->IsAlive() )
					StartThriller();
				if( pHurt->pev->flags & ( FL_MONSTER | FL_CLIENT ) )
				{
					pHurt->pev->punchangle.x = 5;
					pHurt->pev->velocity = pHurt->pev->velocity + gpGlobals->v_forward * -100;
				}
				EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, RANDOM_SOUND_ARRAY( pAttackHitSounds ), 1.0, ATTN_NORM, 0, 100 + RANDOM_LONG( -5, 5 ) );
			}
			else
				EMIT_SOUND_DYN( ENT( pev ), CHAN_WEAPON, RANDOM_SOUND_ARRAY( pAttackMissSounds ), 1.0, ATTN_NORM, 0, 100 + RANDOM_LONG( -5, 5 ) );

			if( RANDOM_LONG( 0, 1 ) )
				AttackSound();
		}
		break;
		default:
			CBaseMonster::HandleAnimEvent( pEvent );
			break;
	}
}

//=========================================================
// Spawn
//=========================================================
void CZombie::Spawn()
{
	Precache();

	SET_MODEL( ENT( pev ), "models/zombie.mdl" );
	UTIL_SetSize( pev, VEC_HUMAN_HULL_MIN, VEC_HUMAN_HULL_MAX );

	pev->solid		= SOLID_SLIDEBOX;
	pev->movetype		= MOVETYPE_STEP;
	m_bloodColor		= BLOOD_COLOR_GREEN;
	pev->health		= gSkillData.zombieHealth;
	pev->max_health		= gSkillData.zombieHealth;
	m_bEnraged		= FALSE;
	m_bPlayingThriller	= FALSE;
	m_iThrillerSeq		= LookupSequence( "thriller" );
	m_flThrillerEnd		= 0.0f;
	pev->view_ofs		= VEC_VIEW;// position of the eyes relative to monster's origin.
	m_flFieldOfView		= 0.5;// indicates the width of this monster's forward view cone ( as a dotproduct result )
	m_MonsterState		= MONSTERSTATE_NONE;
	m_afCapability		= bits_CAP_DOORS_GROUP;

	MonsterInit();
}

//=========================================================
// Precache - precaches all resources this monster needs
//=========================================================
void CZombie::Precache()
{
	PRECACHE_MODEL( "models/zombie.mdl" );

	PRECACHE_SOUND_ARRAY( pAttackHitSounds );
	PRECACHE_SOUND_ARRAY( pAttackMissSounds );
	PRECACHE_SOUND_ARRAY( pAttackSounds );
	PRECACHE_SOUND_ARRAY( pIdleSounds );
	PRECACHE_SOUND_ARRAY( pAlertSounds );
	PRECACHE_SOUND_ARRAY( pPainSounds );
	PRECACHE_SOUND ("zombie/zo_death1.wav");
	PRECACHE_SOUND ("zombie/zo_death2.wav");
	PRECACHE_SOUND ("zombie/zo_death3.wav");
	PRECACHE_SOUND ("zombie/zo_death4.wav");
	PRECACHE_SOUND ("zombie/zo_death5.wav");
	PRECACHE_SOUND ("zombie/zombie_enrage.wav");


}

//=========================================================
// AI Schedules Specific to this monster
//=========================================================

int CZombie::IgnoreConditions( void )
{
	int iIgnore = CBaseMonster::IgnoreConditions();

	if( ( m_Activity == ACT_MELEE_ATTACK1 ) || ( m_Activity == ACT_MELEE_ATTACK1 ) )
	{
#if 0
		if( pev->health < 20 )
			iIgnore |= ( bits_COND_LIGHT_DAMAGE| bits_COND_HEAVY_DAMAGE );
		else
#endif
		if( m_flNextFlinch >= gpGlobals->time )
			iIgnore |= ( bits_COND_LIGHT_DAMAGE | bits_COND_HEAVY_DAMAGE );
	}

	if( ( m_Activity == ACT_SMALL_FLINCH ) || ( m_Activity == ACT_BIG_FLINCH ) )
	{
		if( m_flNextFlinch < gpGlobals->time )
			m_flNextFlinch = gpGlobals->time + ZOMBIE_FLINCH_DELAY;
	}

	return iIgnore;
}