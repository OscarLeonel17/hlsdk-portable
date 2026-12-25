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
//
// Health.cpp
//
// implementation of CHudHealth class
//

#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>

#include "hud.h"
#include "cl_util.h"
#include "parsemsg.h"
#include "const.h"
#include "triangleapi.h"
#include "mobility_int.h"

// Tiempo de espera antes de mostrar Game Over (duracion de player/gordon/gameover.wav = 5s)
#define GAMEOVER_MUSIC_WAIT	5.0f
#define GAMEOVER_FADE_TIME	0.6f

// Variables globales compartidas con cl_dll/view.cpp
int g_iPlayerWaterLevel = 0;
int g_bRespawnBarsActive = 0;
int g_bDrownAnimActive = 0;

// Frases aleatorias para Game Over
static const char *g_szQuotesNormal[] =
{
	"\"AVECES LA VIDA SUELE SER TAN CRUDA, PERO NO ERES CRUDO\"",
	"\"CADA CAIDA TE HACE MAS RAPIDO EN EL PROXIMO INTENTO.\"",
	"\"USA LAS COBERTURAS Y NO AVANCES A CIEGAS.\"",
	"\"SI ESCUCHAS ENEMIGOS CERCA, PREPARA TU MEJOR ARMA.\"",
	"\"NO TODO SE GANA A TIROS: PIENSA ANTES DE ENTRAR.\"",
	"\"RECARGA SIEMPRE ANTES DE CRUZAR UNA PUERTA.\"",
	"\"MANTEN TU TRAJE CARGADO, PUEDE SALVARTE LA VIDA.\"",
	"\"LOS GRANDES SOLDADOS TAMBIEN CAEN Y SE LEVANTAN.\"",
	"\"APUNTA CON CALMA: UN BUEN TIRO VALE MAS QUE DIEZ.\"",
	"\"RESPIRA, REAGRUPATE Y VUELVE A INTENTARLO.\""
};
static const int g_iNumQuotesNormal = (int)( sizeof( g_szQuotesNormal ) / sizeof( g_szQuotesNormal[0] ) );

static const char *g_szQuotesBrutal[] =
{
	"\"ESO DOLIO... MANTENTE LEJOS DE LAS EXPLOSIONES.\"",
	"\"EL FUEGO Y LAS GRANADAS NO PERDONAN A NADIE.\"",
	"\"CUANDO VEAS ALGO BRILLAR O PITAR, CORRE.\"",
	"\"NI EL TRAJE HEV AGUANTA UNA EXPLOSION DE LLENO.\"",
	"\"MIRA POR DONDE PISAS, PODRIA HABER UNA TRAMPA.\"",
	"\"UN PASO ATRAS A TIEMPO VALE MAS QUE CIEN BOTIQUINES.\"",
	"\"NO TE QUEDES QUIETO CUANDO LLUEVEN EXPLOSIVOS.\"",
	"\"RECUERDA: LAS DISTANCIAS SALVAN VIDAS.\"",
	"\"UN FINAL BRUTAL... PERO TU HISTORIA NO TERMINA AQUI.\"",
	"\"LEVANTA LA CABEZA, EN EL PROXIMO INTENTO LO LOGRAS.\""
};
static const int g_iNumQuotesBrutal = (int)( sizeof( g_szQuotesBrutal ) / sizeof( g_szQuotesBrutal[0] ) );

static const char *g_szQuotesDrown[] =
{
	"\"NO TE SUMERJAS MUCHO TIEMPO SIN BUSCAR AIRE.\"",
	"\"VIGILA EL INDICADOR O2 ANTES DE QUEDARTE SIN AIRE.\"",
	"\"EL AGUA NO PERDONA: SAL A LA SUPERFICIE A TIEMPO.\"",
	"\"BUSCA UNA SALIDA O AIRE ANTES DE BAJAR DEMASIADO.\""
};
static const int g_iNumQuotesDrown = (int)( sizeof( g_szQuotesDrown ) / sizeof( g_szQuotesDrown[0] ) );

DECLARE_MESSAGE( m_Health, Health )
DECLARE_MESSAGE( m_Health, Damage )

#define PAIN_NAME "sprites/%d_pain.spr"
#define DAMAGE_NAME "sprites/%d_dmg.spr"

int giDmgHeight, giDmgWidth;

int giDmgFlags[NUM_DMG_TYPES] =
{
	DMG_POISON,
	DMG_ACID,
	DMG_FREEZE | DMG_SLOWFREEZE,
	DMG_DROWN,
	DMG_BURN | DMG_SLOWBURN,
	DMG_NERVEGAS,
	DMG_RADIATION,
	DMG_SHOCK,
	DMG_CALTROP,
	DMG_TRANQ,
	DMG_CONCUSS,
	DMG_HALLUC
};

// Comandos de consola / puente con servidor y botones tactiles
static void Cmd_GameOverTrigger( void )
{
	int iMode = GAMEOVER_MODE_NORMAL;
	if( gEngfuncs.Cmd_Argc() > 1 )
		iMode = atoi( gEngfuncs.Cmd_Argv( 1 ) );

	if( iMode < GAMEOVER_MODE_NORMAL || iMode > GAMEOVER_MODE_DROWN )
		iMode = GAMEOVER_MODE_NORMAL;

	gHUD.m_Health.TriggerGameOver( iMode );
}

static void Cmd_GameOverHide( void )
{
	gHUD.m_Health.HideGameOver();
}

static void Cmd_GameOverRetry( void )
{
	gHUD.m_Health.RetryGameOver();
}

static void Cmd_GameOverMenu( void )
{
	gHUD.m_Health.MenuGameOver();
}

static void Cmd_GameOverNormal( void )
{
	gHUD.m_Health.TriggerGameOver( GAMEOVER_MODE_NORMAL );
}

static void Cmd_GameOverBrutal( void )
{
	gHUD.m_Health.TriggerGameOver( GAMEOVER_MODE_BRUTAL );
}

static void Cmd_GameOverDrown( void )
{
	gHUD.m_Health.TriggerGameOver( GAMEOVER_MODE_DROWN );
}

static void Cmd_DrownAnimStart( void )
{
	gHUD.m_Health.StartDrownAnim();
}

static void Cmd_DrownAnimStop( void )
{
	gHUD.m_Health.StopDrownAnim();
}

// Dibuja texto centrado con salto de linea automatico para que no se corte en tablet
static void DrawCenteredWrappedText( int iStartY, int iMaxWidth, const char *pszText, int r, int g, int b, int iLineStep )
{
	if( !pszText || !pszText[0] )
		return;

	char szLine[256];
	char szWord[128];
	int iLineLen = 0;
	int y = iStartY;
	const char *p = pszText;

	szLine[0] = '\0';

	while( *p )
	{
		while( *p == ' ' )
			p++;

		if( !*p )
			break;

		int iWordLen = 0;
		while( *p && *p != ' ' && iWordLen < (int)sizeof( szWord ) - 1 )
			szWord[iWordLen++] = *p++;
		szWord[iWordLen] = '\0';

		char szCandidate[256];
		if( iLineLen == 0 )
		{
			strncpy( szCandidate, szWord, sizeof( szCandidate ) - 1 );
			szCandidate[sizeof( szCandidate ) - 1] = '\0';
		}
		else
		{
			snprintf( szCandidate, sizeof( szCandidate ), "%s %s", szLine, szWord );
		}

		int iCandW = gHUD.DrawHudStringLen( szCandidate );
		if( iLineLen > 0 && iCandW > iMaxWidth )
		{
			int iDrawW = gHUD.DrawHudStringLen( szLine );
			int x = ( ScreenWidth - iDrawW ) / 2;
			if( x < 8 ) x = 8;
			gHUD.DrawHudString( x, y, ScreenWidth - 8, szLine, r, g, b );
			y += iLineStep;

			strncpy( szLine, szWord, sizeof( szLine ) - 1 );
			szLine[sizeof( szLine ) - 1] = '\0';
			iLineLen = (int)strlen( szLine );
		}
		else
		{
			strncpy( szLine, szCandidate, sizeof( szLine ) - 1 );
			szLine[sizeof( szLine ) - 1] = '\0';
			iLineLen = (int)strlen( szLine );
		}
	}

	if( iLineLen > 0 )
	{
		int iDrawW = gHUD.DrawHudStringLen( szLine );
		int x = ( ScreenWidth - iDrawW ) / 2;
		if( x < 8 ) x = 8;
		gHUD.DrawHudString( x, y, ScreenWidth - 8, szLine, r, g, b );
	}
}

static void DrawCenteredBoldText( int y, const char *pszText, int r, int g, int b )
{
	if( !pszText || !pszText[0] )
		return;

	int iW = gHUD.DrawHudStringLen( pszText );
	int x = ( ScreenWidth - iW ) / 2;
	if( x < 8 ) x = 8;

	// Sombra oscura sutil para que el titulo resalte mejor sobre negro o sprite
	gHUD.DrawHudString( x + 2, y + 2, ScreenWidth - 4, pszText, r / 4, g / 4, b / 4 );
	// Doble pasada para dar efecto de negrita
	gHUD.DrawHudString( x - 1, y, ScreenWidth - 4, pszText, r, g, b );
	gHUD.DrawHudString( x + 1, y, ScreenWidth - 4, pszText, r, g, b );
	gHUD.DrawHudString( x, y, ScreenWidth - 4, pszText, r, g, b );
}

int CHudHealth::Init( void )
{
	HOOK_MESSAGE( Health );
	HOOK_MESSAGE( Damage );

	static int s_bGameOverCmdsRegistered = 0;
	if( !s_bGameOverCmdsRegistered )
	{
		s_bGameOverCmdsRegistered = 1;
		gEngfuncs.pfnAddCommand( "_gameover_trigger", Cmd_GameOverTrigger );
		gEngfuncs.pfnAddCommand( "_gameover_normal", Cmd_GameOverNormal );
		gEngfuncs.pfnAddCommand( "_gameover_brutal", Cmd_GameOverBrutal );
		gEngfuncs.pfnAddCommand( "_gameover_drown", Cmd_GameOverDrown );
		gEngfuncs.pfnAddCommand( "_gameover_hide", Cmd_GameOverHide );
		gEngfuncs.pfnAddCommand( "_gameover_retry", Cmd_GameOverRetry );
		gEngfuncs.pfnAddCommand( "_gameover_menu", Cmd_GameOverMenu );
		gEngfuncs.pfnAddCommand( "_drown_anim_start", Cmd_DrownAnimStart );
		gEngfuncs.pfnAddCommand( "_drown_anim_stop", Cmd_DrownAnimStop );
	}

	m_iHealth = 100;
	m_fFade = 0;
	m_iFlags = 0;
	m_bitsDamage = 0;
	m_fAttackFront = m_fAttackRear = m_fAttackRight = m_fAttackLeft = 0;
	giDmgHeight = 0;
	giDmgWidth = 0;
	m_hBloodSprite = 0;
	m_hGameOverNormal = 0;
	m_hGameOverBrutal = 0;
	m_hGameOverDrown = 0;
	m_flLowHealthBlur = 0.0f;
	m_flDamageBlood = 0.0f;

	m_bGameOverPending = 0;
	m_bGameOverActive = 0;
	m_iGameOverMode = GAMEOVER_MODE_NONE;
	m_iGameOverQuoteIdx = 0;
	m_flGameOverTimer = 0.0f;
	m_flGameOverFade = 0.0f;

	m_flDrownTime = 0.0f;
	g_bDrownAnimActive = 0;
	g_bRespawnBarsActive = 0;
	InitDrownBubbles();

	memset( m_dmg, 0, sizeof( DAMAGE_IMAGE ) * NUM_DMG_TYPES );
	gHUD.AddHudElem( this );
	return 1;
}

void CHudHealth::Reset( void )
{
	// make sure the pain compass is cleared when the player respawns
	m_fAttackFront = m_fAttackRear = m_fAttackRight = m_fAttackLeft = 0;
	m_flLowHealthBlur = 0.0f;
	m_flDamageBlood = 0.0f;

	// Limpiar Game Over y ahogamiento al reiniciar/respawnear
	if( m_bGameOverActive || m_bGameOverPending )
	{
		gEngfuncs.pfnClientCmd( "_gameover_btn_hide\n" );
		gEngfuncs.pfnClientCmd( "_death_show_buttons\n" );
		gEngfuncs.pfnClientCmd( "touch_hide invnext; touch_hide imprev; touch_hide invprev\n" );
	}
	m_bGameOverPending = 0;
	m_bGameOverActive = 0;
	m_iGameOverMode = GAMEOVER_MODE_NONE;
	m_flGameOverTimer = 0.0f;
	m_flGameOverFade = 0.0f;

	if( g_bDrownAnimActive )
		gEngfuncs.pfnClientCmd( "cl_hloe_screen_blur 0\n" );

	g_bDrownAnimActive = 0;
	g_bRespawnBarsActive = 0;
	m_flDrownTime = 0.0f;

	// force all the flashing damage icons to expire
	m_bitsDamage = 0;
	for( int i = 0; i < NUM_DMG_TYPES; i++ )
	{
		m_dmg[i].fExpire = 0;
	}
}

int CHudHealth::VidInit( void )
{
	m_hSprite = 0;
	m_hBloodSprite = SPR_Load( "sprites/blood_screen.spr" );
	m_hGameOverNormal = SPR_Load( "sprites/gameover_normal.spr" );
	m_hGameOverBrutal = SPR_Load( "sprites/gameover_brutal.spr" );
	m_hGameOverDrown  = SPR_Load( "sprites/gameover_drown.spr" );

	m_HUD_dmg_bio = gHUD.GetSpriteIndex( "dmg_bio" ) + 1;
	m_HUD_cross = gHUD.GetSpriteIndex( "cross" );

	giDmgHeight = gHUD.GetSpriteRect( m_HUD_dmg_bio ).right - gHUD.GetSpriteRect( m_HUD_dmg_bio ).left;
	giDmgWidth = gHUD.GetSpriteRect( m_HUD_dmg_bio ).bottom - gHUD.GetSpriteRect( m_HUD_dmg_bio ).top;

	InitDrownBubbles();
	return 1;
}

void CHudHealth::InitDrownBubbles( void )
{
	for( int i = 0; i < DROWN_MAX_BUBBLES; i++ )
	{
		m_Bubbles[i].x = ( (float)( rand() % 960 ) + 20.0f ) / 1000.0f;
		m_Bubbles[i].y = ( (float)( rand() % 1100 ) ) / 1000.0f;
		m_Bubbles[i].speed = 0.16f + ( (float)( rand() % 280 ) ) / 1000.0f;
		m_Bubbles[i].size = 4.0f + ( (float)( rand() % 10 ) );
		m_Bubbles[i].wobble = ( (float)( rand() % 628 ) ) / 100.0f;
		m_Bubbles[i].alpha = 0.22f + ( (float)( rand() % 35 ) ) / 100.0f;
	}
}

void CHudHealth::TriggerGameOver( int iMode )
{
	m_iGameOverMode = iMode;
	m_bGameOverPending = 1;
	m_bGameOverActive = 0;
	m_flGameOverFade = 0.0f;
	m_flLowHealthBlur = 0.0f;
	m_flDamageBlood = 0.0f;

	// Ocultar botones tactiles apenas muere
	gEngfuncs.pfnClientCmd( "_death_hide_buttons\n" );

	// Elegir frase aleatoria segun el tipo de muerte
	if( iMode == GAMEOVER_MODE_BRUTAL )
		m_iGameOverQuoteIdx = rand() % g_iNumQuotesBrutal;
	else if( iMode == GAMEOVER_MODE_DROWN )
		m_iGameOverQuoteIdx = rand() % g_iNumQuotesDrown;
	else
		m_iGameOverQuoteIdx = rand() % g_iNumQuotesNormal;

	if( iMode == GAMEOVER_MODE_DROWN )
		m_flGameOverTimer = 0.15f;
	else
		m_flGameOverTimer = GAMEOVER_MUSIC_WAIT;
}

void CHudHealth::HideGameOver( void )
{
	m_bGameOverPending = 0;
	m_bGameOverActive = 0;
	m_iGameOverMode = GAMEOVER_MODE_NONE;
	m_flGameOverTimer = 0.0f;
	m_flGameOverFade = 0.0f;

	g_bDrownAnimActive = 0;
	gEngfuncs.pfnClientCmd( "cl_hloe_screen_blur 0\n" );
	gEngfuncs.pfnClientCmd( "_gameover_btn_hide\n" );
	gEngfuncs.pfnClientCmd( "_death_show_buttons\n" );
	gEngfuncs.pfnClientCmd( "touch_hide invnext; touch_hide imprev; touch_hide invprev\n" );
}

void CHudHealth::RetryGameOver( void )
{
	HideGameOver();
	gEngfuncs.pfnClientCmd( "reload\n" );
}

void CHudHealth::MenuGameOver( void )
{
	HideGameOver();
	gEngfuncs.pfnClientCmd( "disconnect\n" );
}

void CHudHealth::StartDrownAnim( void )
{
	if( !g_bDrownAnimActive )
	{
		g_bDrownAnimActive = 1;
		m_flDrownTime = 0.0f;
		m_flLowHealthBlur = 0.0f;
		m_flDamageBlood = 0.0f;
		InitDrownBubbles();
	}
}

void CHudHealth::StopDrownAnim( void )
{
	if( g_bDrownAnimActive )
	{
		g_bDrownAnimActive = 0;
		m_flDrownTime = 0.0f;
		gEngfuncs.pfnClientCmd( "cl_hloe_screen_blur 0\n" );
	}
}

int CHudHealth::MsgFunc_Health( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	int x = READ_BYTE();

	m_iFlags |= HUD_ACTIVE;

	if( x != m_iHealth )
	{
		m_fFade = FADE_TIME;
		m_iHealth = x;
	}

	// Si murio, limpia los efectos al instante
	if( m_iHealth <= 0 )
	{
		m_flLowHealthBlur = 0.0f;
		m_flDamageBlood = 0.0f;
	}
	else if( m_bGameOverActive || m_bGameOverPending )
	{
		HideGameOver();
	}

	return 1;
}

int CHudHealth::MsgFunc_Damage( const char *pszName, int iSize, void *pbuf )
{
	BEGIN_READ( pbuf, iSize );
	int armor = READ_BYTE();	// armor
	int damageTaken = READ_BYTE();	// health
	long bitsDamage = READ_LONG(); // damage bits

	vec3_t vecFrom;
	for( int i = 0; i < 3; i++ )
		vecFrom[i] = READ_COORD();

	UpdateTiles( gHUD.m_flTime, bitsDamage );

	if( damageTaken > 0 || armor > 0 )
	{
		CalcDamageDirection( vecFrom );

		if( damageTaken > 0 && m_iHealth > 0 && !g_bDrownAnimActive )
			m_flDamageBlood = 1.0f;

		if( gMobileEngfuncs && damageTaken > 0 )
		{
			float time = damageTaken * 4.0f;
			if( time > 200.0f )
				time = 200.0f;
			gMobileEngfuncs->pfnVibrate( time, 0 );
		}
	}

	return 1;
}

void CHudHealth::GetPainColor( int &r, int &g, int &b )
{
	if( m_iHealth > 25 )
	{
		UnpackRGB( r, g, b, RGB_YELLOWISH );
	}
	else
	{
		r = 250;
		g = 0;
		b = 0;
	}
}

void CHudHealth::DrawFullScreenSprite( HSPRITE hSprite, float flAlpha )
{
	if( !hSprite || flAlpha <= 0.005f || !gEngfuncs.pTriAPI )
		return;

	struct model_s *pModel = (struct model_s *)gEngfuncs.GetSpritePointer( hSprite );
	if( !pModel || !gEngfuncs.pTriAPI->SpriteTexture( pModel, 0 ) )
		return;

	SCREENINFO realScr;
	memset( &realScr, 0, sizeof( realScr ) );
	realScr.iSize = sizeof( realScr );
	realScr.iFlags = 0;
	gEngfuncs.pfnGetScreenInfo( &realScr );

	float flDrawW = (float)Q_max( ScreenWidth, realScr.iWidth );
	float flDrawH = (float)Q_max( ScreenHeight, realScr.iHeight );

	float flVidW = gEngfuncs.pfnGetCvarFloat( "width" );
	float flVidH = gEngfuncs.pfnGetCvarFloat( "height" );
	if( flVidW > flDrawW && flVidH > flDrawH )
	{
		flDrawW = flVidW;
		flDrawH = flVidH;
	}
	else if( flDrawW <= (float)ScreenWidth )
	{
		float flHudScale = gEngfuncs.pfnGetCvarFloat( "hud_scale" );
		if( flHudScale > 1.0f )
		{
			flDrawW *= flHudScale;
			flDrawH *= flHudScale;
		}
	}

	gEngfuncs.pTriAPI->RenderMode( kRenderTransAlpha );
	gEngfuncs.pTriAPI->CullFace( TRI_NONE );
	gEngfuncs.pTriAPI->Color4f( 1.0f, 1.0f, 1.0f, flAlpha );

	gEngfuncs.pTriAPI->Begin( TRI_QUADS );
		gEngfuncs.pTriAPI->TexCoord2f( 0.0f, 0.0f );
		gEngfuncs.pTriAPI->Vertex3f( 0.0f, 0.0f, 0.0f );

		gEngfuncs.pTriAPI->TexCoord2f( 1.0f, 0.0f );
		gEngfuncs.pTriAPI->Vertex3f( flDrawW, 0.0f, 0.0f );

		gEngfuncs.pTriAPI->TexCoord2f( 1.0f, 1.0f );
		gEngfuncs.pTriAPI->Vertex3f( flDrawW, flDrawH, 0.0f );

		gEngfuncs.pTriAPI->TexCoord2f( 0.0f, 1.0f );
		gEngfuncs.pTriAPI->Vertex3f( 0.0f, flDrawH, 0.0f );
	gEngfuncs.pTriAPI->End();

	gEngfuncs.pTriAPI->Color4f( 1.0f, 1.0f, 1.0f, 1.0f );
	gEngfuncs.pTriAPI->RenderMode( kRenderNormal );
	gEngfuncs.pTriAPI->CullFace( TRI_FRONT );
}

// Dibuja los sprites de Game Over centrados SIN estirarlos (mantiene su proporcion cuadrada/original)
void CHudHealth::DrawAspectSpriteCentered( HSPRITE hSprite, float flAlpha )
{
	if( !hSprite || flAlpha <= 0.005f || !gEngfuncs.pTriAPI )
		return;

	struct model_s *pModel = (struct model_s *)gEngfuncs.GetSpritePointer( hSprite );
	if( !pModel || !gEngfuncs.pTriAPI->SpriteTexture( pModel, 0 ) )
		return;

	SCREENINFO realScr;
	memset( &realScr, 0, sizeof( realScr ) );
	realScr.iSize = sizeof( realScr );
	realScr.iFlags = 0;
	gEngfuncs.pfnGetScreenInfo( &realScr );

	float flDrawW = (float)Q_max( ScreenWidth, realScr.iWidth );
	float flDrawH = (float)Q_max( ScreenHeight, realScr.iHeight );

	float flVidW = gEngfuncs.pfnGetCvarFloat( "width" );
	float flVidH = gEngfuncs.pfnGetCvarFloat( "height" );
	if( flVidW > flDrawW && flVidH > flDrawH )
	{
		flDrawW = flVidW;
		flDrawH = flVidH;
	}
	else if( flDrawW <= (float)ScreenWidth )
	{
		float flHudScale = gEngfuncs.pfnGetCvarFloat( "hud_scale" );
		if( flHudScale > 1.0f )
		{
			flDrawW *= flHudScale;
			flDrawH *= flHudScale;
		}
	}

	float flSprW = (float)SPR_Width( hSprite, 0 );
	float flSprH = (float)SPR_Height( hSprite, 0 );
	if( flSprW <= 0.0f || flSprH <= 0.0f )
	{
		flSprW = 1.0f;
		flSprH = 1.0f;
	}

	float flAspect = flSprW / flSprH;
	float flFitH = flDrawH;
	float flFitW = flFitH * flAspect;
	if( flFitW > flDrawW )
	{
		flFitW = flDrawW;
		flFitH = flFitW / flAspect;
	}

	float flX0 = ( flDrawW - flFitW ) * 0.5f;
	float flY0 = ( flDrawH - flFitH ) * 0.5f;
	float flX1 = flX0 + flFitW;
	float flY1 = flY0 + flFitH;

	gEngfuncs.pTriAPI->RenderMode( kRenderTransAlpha );
	gEngfuncs.pTriAPI->CullFace( TRI_NONE );
	gEngfuncs.pTriAPI->Color4f( 1.0f, 1.0f, 1.0f, flAlpha );

	gEngfuncs.pTriAPI->Begin( TRI_QUADS );
		gEngfuncs.pTriAPI->TexCoord2f( 0.0f, 0.0f );
		gEngfuncs.pTriAPI->Vertex3f( flX0, flY0, 0.0f );

		gEngfuncs.pTriAPI->TexCoord2f( 1.0f, 0.0f );
		gEngfuncs.pTriAPI->Vertex3f( flX1, flY0, 0.0f );

		gEngfuncs.pTriAPI->TexCoord2f( 1.0f, 1.0f );
		gEngfuncs.pTriAPI->Vertex3f( flX1, flY1, 0.0f );

		gEngfuncs.pTriAPI->TexCoord2f( 0.0f, 1.0f );
		gEngfuncs.pTriAPI->Vertex3f( flX0, flY1, 0.0f );
	gEngfuncs.pTriAPI->End();

	gEngfuncs.pTriAPI->Color4f( 1.0f, 1.0f, 1.0f, 1.0f );
	gEngfuncs.pTriAPI->RenderMode( kRenderNormal );
	gEngfuncs.pTriAPI->CullFace( TRI_FRONT );
}

void CHudHealth::DrawCinematicBars( float flRatio )
{
	int iBarH = (int)( (float)ScreenHeight * flRatio );
	if( iBarH < 1 )
		return;

	gEngfuncs.pfnFillRGBABlend( 0, 0, ScreenWidth, iBarH, 0, 0, 0, 255 );
	gEngfuncs.pfnFillRGBABlend( 0, ScreenHeight - iBarH, ScreenWidth, iBarH, 0, 0, 0, 255 );
}

void CHudHealth::DrawDrownSequence( float flDt )
{
	if( !g_bDrownAnimActive )
		return;

	m_flDrownTime += flDt;

	// Tinte azulado tenue bajo el agua
	gEngfuncs.pfnFillRGBABlend( 0, 0, ScreenWidth, ScreenHeight, 10, 48, 85, 65 );

	// Burbujas translucidas subiendo
	for( int i = 0; i < DROWN_MAX_BUBBLES; i++ )
	{
		m_Bubbles[i].y -= m_Bubbles[i].speed * flDt;
		m_Bubbles[i].wobble += flDt * 2.5f;

		if( m_Bubbles[i].y < -0.05f )
		{
			m_Bubbles[i].y = 1.02f + ( (float)( rand() % 150 ) ) / 1000.0f;
			m_Bubbles[i].x = ( (float)( rand() % 960 ) + 20.0f ) / 1000.0f;
		}

		float flOsc = (float)sin( m_Bubbles[i].wobble ) * 0.012f;
		int bx = (int)( ( m_Bubbles[i].x + flOsc ) * (float)ScreenWidth );
		int by = (int)( m_Bubbles[i].y * (float)ScreenHeight );
		int bs = (int)m_Bubbles[i].size;
		int ba = (int)( m_Bubbles[i].alpha * 255.0f );

		if( bs < 2 ) bs = 2;

		gEngfuncs.pfnFillRGBABlend( bx, by, bs, bs, 180, 230, 255, ba / 2 );
		gEngfuncs.pfnFillRGBABlend( bx + 1, by + 1, Q_max( 1, bs / 3 ), Q_max( 1, bs / 3 ), 240, 252, 255, ba );
	}

	// Barras negras cinematograficas arriba y abajo
	DrawCinematicBars( 0.12f );
}

void CHudHealth::DrawGameOver( float flDt )
{
	if( m_bGameOverPending )
	{
		m_flGameOverTimer -= flDt;
		if( m_flGameOverTimer <= 0.0f )
		{
			m_flGameOverTimer = 0.0f;
			m_bGameOverPending = 0;
			m_bGameOverActive = 1;
			m_flGameOverFade = 0.0f;
			g_bDrownAnimActive = 0;
			gEngfuncs.pfnClientCmd( "_gameover_btn_show\n" );
		}
		return;
	}

	if( !m_bGameOverActive )
		return;

	if( m_flGameOverFade < 1.0f )
	{
		m_flGameOverFade += flDt / GAMEOVER_FADE_TIME;
		if( m_flGameOverFade > 1.0f )
			m_flGameOverFade = 1.0f;
	}

	// Fondo negro total (cubre toda la pantalla)
	int iBgAlpha = (int)( m_flGameOverFade * 255.0f );
	gEngfuncs.pfnFillRGBABlend( 0, 0, ScreenWidth, ScreenHeight, 0, 0, 0, iBgAlpha );

	if( !m_hGameOverNormal ) m_hGameOverNormal = SPR_Load( "sprites/gameover_normal.spr" );
	if( !m_hGameOverBrutal ) m_hGameOverBrutal = SPR_Load( "sprites/gameover_brutal.spr" );
	if( !m_hGameOverDrown  ) m_hGameOverDrown  = SPR_Load( "sprites/gameover_drown.spr" );

	const char *pszTitle = "TU MORISTES";
	const char *pszQuote = g_szQuotesNormal[m_iGameOverQuoteIdx % g_iNumQuotesNormal];
	HSPRITE hModeSprite = m_hGameOverNormal;

	if( m_iGameOverMode == GAMEOVER_MODE_BRUTAL )
	{
		pszTitle = "MORISTES BRUTALMENTE";
		pszQuote = g_szQuotesBrutal[m_iGameOverQuoteIdx % g_iNumQuotesBrutal];
		hModeSprite = m_hGameOverBrutal;
	}
	else if( m_iGameOverMode == GAMEOVER_MODE_DROWN )
	{
		pszTitle = "TE AHOGASTES";
		pszQuote = g_szQuotesDrown[m_iGameOverQuoteIdx % g_iNumQuotesDrown];
		hModeSprite = m_hGameOverDrown;
	}

	// Dibuja tu sprite personalizado centrado sin deformar
	if( hModeSprite )
		DrawAspectSpriteCentered( hModeSprite, m_flGameOverFade );

	if( m_flGameOverFade < 0.25f )
		return;

	float flTextAlpha = ( m_flGameOverFade - 0.25f ) / 0.75f;
	if( flTextAlpha > 1.0f ) flTextAlpha = 1.0f;
	if( flTextAlpha < 0.0f ) flTextAlpha = 0.0f;

	int iRedR = (int)( 235.0f * flTextAlpha );
	int iRedG = (int)( 20.0f * flTextAlpha );
	int iRedB = (int)( 20.0f * flTextAlpha );

	int iWhite = (int)( 245.0f * flTextAlpha );

	int iLineStep = Q_max( gHUD.m_scrinfo.iCharHeight + 4, 16 );

	// Solo dibuja el texto rojo si falta el sprite de ese modo (para no encimarlo a tus dibujos)
	if( !hModeSprite )
	{
		int iTitleY = (int)( (float)ScreenHeight * 0.29f );
		DrawCenteredBoldText( iTitleY, pszTitle, iRedR, iRedG, iRedB );
	}

	// Dos opciones blancas centradas (coinciden con go_retry y go_menu)
	int iRetryY = (int)( (float)ScreenHeight * 0.56f );
	int iMenuY = (int)( (float)ScreenHeight * 0.65f );
	DrawCenteredBoldText( iRetryY, "REGRESAR AL PUNTO DE CONTROL", iWhite, iWhite, iWhite );
	DrawCenteredBoldText( iMenuY, "IR AL MENU", iWhite, iWhite, iWhite );

	// Frase aleatoria abajo
	int iQuoteY = (int)( (float)ScreenHeight * 0.81f );
	int iQuoteMaxW = (int)( (float)ScreenWidth * 0.86f );
	DrawCenteredWrappedText( iQuoteY, iQuoteMaxW, pszQuote, iWhite, iWhite, iWhite, iLineStep );
}

void CHudHealth::DrawLowHealthEffects( void )
{
	if( m_iHealth <= 0 || g_bDrownAnimActive || m_bGameOverActive )
	{
		m_flLowHealthBlur = 0.0f;
		m_flDamageBlood = 0.0f;
		return;
	}

	float flDt = (float)gHUD.m_flTimeDelta;
	if( flDt < 0.0f )
		flDt = 0.0f;

	float flTargetLow = 0.0f;
	if( m_iHealth <= 10 )
		flTargetLow = 1.0f;
	else if( m_iHealth < 35 )
		flTargetLow = ( 35.0f - (float)m_iHealth ) / 25.0f;

	m_flLowHealthBlur += ( flTargetLow - m_flLowHealthBlur ) * Q_min( flDt * 5.0f, 1.0f );
	if( m_flLowHealthBlur < 0.005f )
		m_flLowHealthBlur = 0.0f;

	if( m_flDamageBlood > 0.0f )
	{
		m_flDamageBlood -= flDt / 0.75f;
		if( m_flDamageBlood < 0.0f )
			m_flDamageBlood = 0.0f;
	}

	if( m_flLowHealthBlur > 0.005f )
	{
		int iRedAlpha = (int)( m_flLowHealthBlur * 110.0f );
		gEngfuncs.pfnFillRGBABlend( 0, 0, ScreenWidth, ScreenHeight, 155, 10, 10, iRedAlpha );
	}

	float flBloodAlpha = Q_max( m_flLowHealthBlur, m_flDamageBlood );
	if( flBloodAlpha > 0.005f && m_hBloodSprite )
	{
		DrawFullScreenSprite( m_hBloodSprite, flBloodAlpha );
	}
}

int CHudHealth::Draw( float flTime )
{
	int r, g, b;
	int a = 0, x, y;
	int HealthWidth;

	float flDt = (float)gHUD.m_flTimeDelta;
	if( flDt < 0.0f )
		flDt = 0.0f;
	if( flDt > 0.25f )
		flDt = 0.25f;

	if( !gEngfuncs.IsSpectateOnly() )
	{
		if( g_bDrownAnimActive && !m_bGameOverActive )
		{
			DrawDrownSequence( flDt );
			DrawGameOver( flDt );
			return 1;
		}

		if( g_bRespawnBarsActive && m_iHealth > 0 && !m_bGameOverActive )
			DrawCinematicBars( 0.12f );

		DrawLowHealthEffects();
		DrawGameOver( flDt );

		if( m_bGameOverActive )
			return 1;
	}

	if( ( gHUD.m_iHideHUDDisplay & HIDEHUD_HEALTH ) || gEngfuncs.IsSpectateOnly() )
		return 1;

	if( !m_hSprite )
		m_hSprite = LoadSprite( PAIN_NAME );

	if( m_fFade )
	{
		m_fFade -= ( (float)gHUD.m_flTimeDelta * 20.0f );
		if( m_fFade <= 0 )
		{
			a = MIN_ALPHA;
			m_fFade = 0;
		}

		a = MIN_ALPHA + ( m_fFade / FADE_TIME ) * 128;
	}
	else
		a = MIN_ALPHA;

	if( m_iHealth <= 15 )
		a = 255;

	GetPainColor( r, g, b );
	ScaleColors( r, g, b, a );

	if( gHUD.m_iWeaponBits & ( 1 << ( WEAPON_SUIT ) ) )
	{
		HealthWidth = gHUD.GetSpriteRect( gHUD.m_HUD_number_0 ).right - gHUD.GetSpriteRect( gHUD.m_HUD_number_0 ).left;
		int CrossWidth = gHUD.GetSpriteRect( m_HUD_cross ).right - gHUD.GetSpriteRect( m_HUD_cross ).left;

		y = ScreenHeight - gHUD.m_iFontHeight - gHUD.m_iFontHeight / 2;
		x = CrossWidth / 2;

		SPR_Set( gHUD.GetSprite( m_HUD_cross ), r, g, b );
		SPR_DrawAdditive( 0, x, y, &gHUD.GetSpriteRect( m_HUD_cross ) );

		x = CrossWidth + HealthWidth / 2;

		x = gHUD.DrawHudNumber( x, y + gHUD.m_iHudNumbersYOffset, DHN_3DIGITS | DHN_DRAWZERO, m_iHealth, r, g, b );

		x += HealthWidth / 2;

		int iHeight = gHUD.m_iFontHeight;
		int iWidth = HealthWidth / 10;
		UnpackRGB( r, g, b, RGB_YELLOWISH );
		FillRGBA( x, y + gHUD.m_iHudNumbersYOffset, iWidth, iHeight, r, g, b, a );
	}

	DrawDamage( flTime );
	return DrawPain( flTime );
}

void CHudHealth::CalcDamageDirection( vec3_t vecFrom )
{
	vec3_t forward, right, up;
	float side, front;
	vec3_t vecOrigin, vecAngles;

	if( !vecFrom[0] && !vecFrom[1] && !vecFrom[2] )
	{
		m_fAttackFront = m_fAttackRear = m_fAttackRight = m_fAttackLeft = 0;
		return;
	}

	memcpy( vecOrigin, gHUD.m_vecOrigin, sizeof( vec3_t ) );
	memcpy( vecAngles, gHUD.m_vecAngles, sizeof( vec3_t ) );

	VectorSubtract( vecFrom, vecOrigin, vecFrom );

	float flDistToTarget = vecFrom.Length();

	vecFrom = vecFrom.Normalize();
	AngleVectors( vecAngles, forward, right, up );

	front = DotProduct( vecFrom, right );
	side = DotProduct( vecFrom, forward );

	if( flDistToTarget <= 50 )
	{
		m_fAttackFront = m_fAttackRear = m_fAttackRight = m_fAttackLeft = 1;
	}
	else
	{
		if( side > 0.0f )
		{
			if( side > 0.3f )
				m_fAttackFront = Q_max( m_fAttackFront, side );
		}
		else
		{
			float f = fabs( side );
			if( f > 0.3f )
				m_fAttackRear = Q_max( m_fAttackRear, f );
		}

		if( front > 0.0f )
		{
			if( front > 0.3f )
				m_fAttackRight = Q_max( m_fAttackRight, front );
		}
		else
		{
			float f = fabs( front );
			if( f > 0.3f )
				m_fAttackLeft = Q_max( m_fAttackLeft, f );
		}
	}
}

int CHudHealth::DrawPain( float flTime )
{
	if( !( m_fAttackFront || m_fAttackRear || m_fAttackLeft || m_fAttackRight ) )
		return 1;

	int r, g, b;
	int x, y, a, shade;

	a = 255;

	float fFade = gHUD.m_flTimeDelta * 2;

	if( m_fAttackFront > 0.4f )
	{
		GetPainColor( r, g, b );
		shade = a * Q_max( m_fAttackFront, 0.5f );
		ScaleColors( r, g, b, shade );
		SPR_Set( m_hSprite, r, g, b );

		x = ScreenWidth / 2 - SPR_Width( m_hSprite, 0 ) / 2;
		y = ScreenHeight / 2 - SPR_Height( m_hSprite, 0 ) * 3;
		SPR_DrawAdditive( 0, x, y, NULL );
		m_fAttackFront = Q_max( 0, m_fAttackFront - fFade );
	}
	else
		m_fAttackFront = 0;

	if( m_fAttackRight > 0.4f )
	{
		GetPainColor( r, g, b );
		shade = a * Q_max( m_fAttackRight, 0.5f );
		ScaleColors( r, g, b, shade );
		SPR_Set( m_hSprite, r, g, b );

		x = ScreenWidth / 2 + SPR_Width( m_hSprite, 1 ) * 2;
		y = ScreenHeight / 2 - SPR_Height( m_hSprite, 1 ) / 2;
		SPR_DrawAdditive( 1, x, y, NULL );
		m_fAttackRight = Q_max( 0, m_fAttackRight - fFade );
	}
	else
		m_fAttackRight = 0;

	if( m_fAttackRear > 0.4f )
	{
		GetPainColor( r, g, b );
		shade = a * Q_max( m_fAttackRear, 0.5f );
		ScaleColors( r, g, b, shade );
		SPR_Set( m_hSprite, r, g, b );

		x = ScreenWidth / 2 - SPR_Width( m_hSprite, 2 ) / 2;
		y = ScreenHeight / 2 + SPR_Height( m_hSprite, 2 ) * 2;
		SPR_DrawAdditive( 2, x, y, NULL );
		m_fAttackRear = Q_max( 0, m_fAttackRear - fFade );
	}
	else
		m_fAttackRear = 0;

	if( m_fAttackLeft > 0.4f )
	{
		GetPainColor( r, g, b );
		shade = a * Q_max( m_fAttackLeft, 0.5f );
		ScaleColors( r, g, b, shade );
		SPR_Set( m_hSprite, r, g, b );

		x = ScreenWidth / 2 - SPR_Width( m_hSprite, 3 ) * 3;
		y = ScreenHeight / 2 - SPR_Height( m_hSprite, 3 ) / 2;
		SPR_DrawAdditive( 3, x, y, NULL );
		m_fAttackLeft = Q_max( 0, m_fAttackLeft - fFade );
	}
	else
		m_fAttackLeft = 0;

	return 1;
}

int CHudHealth::DrawDamage( float flTime )
{
	int i, r, g, b, a;
	DAMAGE_IMAGE *pdmg;

	if( !m_bitsDamage )
		return 1;

	UnpackRGB( r, g, b, RGB_YELLOWISH );

	a = (int)( fabs( sin( flTime * 2.0f ) ) * 256.0f );

	ScaleColors( r, g, b, a );

	for( i = 0; i < NUM_DMG_TYPES; i++ )
	{
		if( m_bitsDamage & giDmgFlags[i] )
		{
			pdmg = &m_dmg[i];
			SPR_Set( gHUD.GetSprite( m_HUD_dmg_bio + i ), r, g, b );
			SPR_DrawAdditive( 0, pdmg->x, pdmg->y, &gHUD.GetSpriteRect( m_HUD_dmg_bio + i ) );

			pdmg->fExpire = Q_min( flTime + DMG_IMAGE_LIFE, pdmg->fExpire );

			if( pdmg->fExpire <= flTime && a < 40 )
			{
				pdmg->fExpire = 0;

				int y = pdmg->y;
				pdmg->x = pdmg->y = 0;

				for( int j = 0; j < NUM_DMG_TYPES; j++ )
				{
					pdmg = &m_dmg[j];
					if( ( pdmg->y ) && ( pdmg->y < y ) )
						pdmg->y += giDmgHeight;
				}

				m_bitsDamage &= ~giDmgFlags[i];
			}
		}
	}

	return 1;
}

void CHudHealth::UpdateTiles( float flTime, long bitsDamage )
{
	DAMAGE_IMAGE *pdmg;

	long bitsOn = ~m_bitsDamage & bitsDamage;

	for( int i = 0; i < NUM_DMG_TYPES; i++ )
	{
		pdmg = &m_dmg[i];

		if( m_bitsDamage & giDmgFlags[i] )
		{
			pdmg->fExpire = flTime + DMG_IMAGE_LIFE;
			if( !pdmg->fBaseline )
				pdmg->fBaseline = flTime;
		}

		if( bitsOn & giDmgFlags[i] )
		{
			pdmg->x = giDmgWidth / 8;
			pdmg->y = ScreenHeight - giDmgHeight * 2;
			pdmg->fExpire = flTime + DMG_IMAGE_LIFE;

			for( int j = 0; j < NUM_DMG_TYPES; j++ )
			{
				if( j == i )
					continue;

				pdmg = &m_dmg[j];
				if( pdmg->y )
					pdmg->y -= giDmgHeight;
			}
		}
	}

	m_bitsDamage |= bitsDamage;
}