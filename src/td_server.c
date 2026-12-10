/*
	Copyright (c) 2026 KyroSpades contributors

	This file is part of KyroSpades.

	KyroSpades is free software: you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation, either version 3 of the License, or
	(at your option) any later version.

	KyroSpades is distributed in the hope that it will be useful,
	but WITHOUT ANY WARRANTY; without even the implied warranty of
	MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
	GNU General Public License for more details.

	You should have received a copy of the GNU General Public License
	along with KyroSpades.  If not, see <http://www.gnu.org/licenses/>.
*/

/* The embedded tower defense server, second stone: THE HORDE.

   A faithful port of the XRspades Tower Defense host (Sources/Training
   at xrs_td), grunts alone this stone: the waves the field raises, the
   walkers that walk them, the teeth that meet the core, and the words
   - chats, trails, vetoes - the whole of it speaks. Everything the
   XRspades server runs, the same numbers, the same order, the same
   prose on the wire, so the client needs no second dialect.

   What runs here, in the order the source runs it:
   - the map is served carrying its core: the column at the cell the
     map's settings name (or the map's heart, on the nearest land),
     two blocks on a named foot, three on the top of unnamed ground,
     always the builders' violet 0x7F3080FF, and the CTF book points
     the intel and the tent at it so the client draws the objective;
   - the settings file beside the map - python-lite, the map's own
     name with .txt - names the core's cell and up to ten zombie
     spawn sites; sites unnamed leave the field its own four corners;
   - the horde itself (td_horde.c) reads the columns, floods its
     fields, ranks the corners, and raises each wave in a clearing on
     the way in;
   - every walker is a body the physics (td_physics.c) steps at
     1/60 s, steered by the port of the source's own steer: heel
     prints, the pack's single file, the strayed read, the dig
     licences, the stuck clocks, the fling, the mercy of the road;
   - the teeth meet the core on its own ground - a bite a 0.8 s, ten
     off the core, an alarm a 4 s - and any person within three;
   - the defenders' own shots the client never reports (it sends no
     Hit), so the server casts them itself: the eye's ray against the
     walkers' bands, the spade's reach as melee, and the TD rule that
     nobody runs dry - the magazine refills behind every answer;
   - the ways in said as paths (smoke sub 2), a front a colour, the
     reading blinked at the source's own beat;
   - the veto: the sphere around the core in silence, and the field's
     own word - "That block would seal the last way in." - on every
     build and line that would close the last door.

   What this stone does not carry yet, as the source has it and the
   stones to come will port it: the specials (the spitter, the
   leaper, the tank, the healer, the boomer), the hunt field, the
   grenades and their craters, the sentry guns, the store, the ping of
   a streaming spawn, and the record book. Grenades a client throws
   are read and shelved: the client animates its own throw, and the
   burst this host does not speak.

   Coordinates are the wire's own throughout: x east, y north, z
   top-down, positions the hip the PositionData carries. */

#include <enet/enet.h>
#include <pthread.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "libdeflate.h"
#include "libvxl.h"
#include "log.h"
#include "file.h"
#include "player.h"
#include "smoke_ext.h"
#include "td_server.h"
#include "td_horde.h"
#include "td_physics.h"

#define TD_SERVER_PORT 32890
#define TD_SERVER_MAP_CHUNK 1024
#define TD_SERVER_MAX_NAME 16
#define TD_CORE_ZONE_RADIUS 5
#define TD_CORE_RESEND_SECONDS 5

/* The walkers: ids 4 through 253. The host is the id 0 the client
   already is and its fellow defenders hold the ids one to three,
   so the horde's own bounds start above the seats at the table.
   The source's own bounds, the wave's whole weight. */
#define TD_ZOMBIE_MAX 250
#define TD_ZOMBIE_ID_FIRST 4
#define TD_ZOMBIE_ID_LAST (TD_ZOMBIE_ID_FIRST + TD_ZOMBIE_MAX - 1)
#define TD_HEEL_N 64
#define TD_TICK (1.0 / 60.0)
#define TD_UPDATE_EVERY 6 /* world updates: ten a second */

/* The extension the outfits ride, and its packet. */
#define TD_EXT_OUTFIT_ID 0x35
#define TD_EXT_PIEMENU_ID 0x31
#define TD_EXT_TEAMPLAY_ID 48
#define TD_PACKET_PIEMENU_ID 0x71
#define TD_PACKET_TEAMPLAY_ID 112
#define TD_TEAMPLAY_REASON_MAX 64
#define TD_PING_DURATION 10.0F
#define TD_PING_INTERVAL 1.0
#define TD_PACKET_SETOUTFIT_ID 117
#define TD_PACKET_CRUSH_KICK_ID 40 /* the client's own word for the bite's kick */
#define TD_OUTFIT_ZOMBIE 64

/* The kill types and the tools, the wire's own words. */
#define TD_KILL_WEAPON 0
#define TD_KILL_HEADSHOT 1
#define TD_KILL_MELEE 2
#define TD_KILL_GRENADE 3
#define TD_KILL_FALL 4
#define TD_TOOL_SPADE 0
#define TD_TOOL_BLOCK 1
#define TD_TOOL_WEAPON 2
#define TD_BUILD_BLOCK 0
#define TD_DESTROY_BLOCK 1
#define TD_TEAM_SPECTATOR 255 /* the bench's own word, the client's TEAM_SPECTATOR */

/* The guns, the source's own stock tier: delay, clip, stock, and the
   four bands' damage - torso, head, arms, legs. */
typedef struct {
	float delay;
	int clip, stock;
	int damage[4];
} td_gun_spec;

static const td_gun_spec td_guns[3] = {
	{0.5F, 10, 50, {49, 100, 33, 33}},   /* rifle */
	{0.11F, 30, 120, {29, 75, 18, 18}},  /* SMG */
	{1.0F, 6, 48, {27, 37, 16, 16}},    /* shotgun */
};

/* The fronts' own colours, one a corner, RGB packed as the source
   holds them. */
static const uint32_t td_front_colour[TD_H_SITES] = {
	0xFF8000, 0xFF38B8, 0x3098FF, 0xFFE530, 0xFF2828,
	0x40FF40, 0x00F0E8, 0xB050FF, 0xC8FF40, 0x20D0A0
};

/* ------------------------------------------------------------------ */
/* the store: the catalogue, the coin of the horde                      */
/* ------------------------------------------------------------------ */

/* The store's own catalogue, the wire's own indices - the same 38
   cards the client's shelf reads, the skus its /buy words carry, the
   prices its pak words say. The server is the only place a Zedcred is
   counted, so the wire says the prices again: the shelf can never
   show another number than the one the buy charges. */
#define TD_STORE_ITEMS 38
#define TD_STORE_NONE 255
enum {
	TD_STORE_WEAPON = 0,      /* arg: the gun unlocked */
	TD_STORE_GUN_DAMAGE,      /* arg: the gun paid a damage band */
	TD_STORE_AMMO,
	TD_STORE_GRENADES,
	TD_STORE_HEALTH,
	TD_STORE_BLOCKS,
	TD_STORE_MAX_HP,          /* arg: the bonus, permanent */
	TD_STORE_SPEED,           /* arg: the percent, permanent */
	TD_STORE_CORE_REPAIR,     /* arg: the health mended */
	TD_STORE_CORE_MAX_HP,     /* arg: the plating, permanent */
	TD_STORE_TURRET,          /* arg: the level (a later stone) */
	TD_STORE_WEAPON_SKIN      /* arg: the gun dressed */
};
typedef struct {
	const char* sku;
	const char* label;
	int price;
	unsigned char category;
	unsigned char effect;
	unsigned char arg;
	unsigned char max_level; /* 255: a consumable, always another */
	unsigned char prereq;    /* TD_STORE_NONE: none */
} td_store_item;
static const td_store_item td_store_catalog[TD_STORE_ITEMS] = {
	{"rifle", "Rifle", 0, 0, TD_STORE_WEAPON, 0, 1, TD_STORE_NONE},
	{"smg", "SMG", 20, 0, TD_STORE_WEAPON, 1, 1, TD_STORE_NONE},
	{"shotgun", "Shotgun", 30, 0, TD_STORE_WEAPON, 2, 1, TD_STORE_NONE},
	{"rifle_dmg1", "Rifle: heavy round", 25, 1, TD_STORE_GUN_DAMAGE, 0, 1, 0},
	{"rifle_dmg2", "Rifle: heaviest", 40, 1, TD_STORE_GUN_DAMAGE, 0, 1, 3},
	{"smg_dmg1", "SMG: heavy round", 30, 1, TD_STORE_GUN_DAMAGE, 1, 1, 1},
	{"smg_dmg2", "SMG: heaviest", 45, 1, TD_STORE_GUN_DAMAGE, 1, 1, 5},
	{"shotgun_dmg1", "Shotgun: buck shot", 35, 1, TD_STORE_GUN_DAMAGE, 2, 1, 2},
	{"shotgun_dmg2", "Shotgun: slug", 50, 1, TD_STORE_GUN_DAMAGE, 2, 1, 7},
	{"ammo", "Ammo refill", 5, 1, TD_STORE_AMMO, 0, 255, TD_STORE_NONE},
	{"grenades", "Grenade", 6, 1, TD_STORE_GRENADES, 1, 255, TD_STORE_NONE},
	{"hp1", "Tough skin I", 15, 1, TD_STORE_MAX_HP, 25, 1, TD_STORE_NONE},
	{"hp2", "Tough skin II", 25, 1, TD_STORE_MAX_HP, 25, 1, 11},
	{"hp3", "Tough skin III", 40, 1, TD_STORE_MAX_HP, 25, 1, 12},
	{"speed1", "Light feet I", 20, 1, TD_STORE_SPEED, 10, 1, TD_STORE_NONE},
	{"speed2", "Light feet II", 35, 1, TD_STORE_SPEED, 10, 1, 14},
	{"health", "Field dressing", 8, 1, TD_STORE_HEALTH, 0, 255, TD_STORE_NONE},
	{"blocks", "Block bundle", 4, 1, TD_STORE_BLOCKS, 10, 255, TD_STORE_NONE},
	{"repair", "Patch the core", 12, 2, TD_STORE_CORE_REPAIR, 25, 255, TD_STORE_NONE},
	{"core_hp1", "Core plating I", 18, 2, TD_STORE_CORE_MAX_HP, 25, 1, TD_STORE_NONE},
	{"core_hp2", "Core plating II", 30, 2, TD_STORE_CORE_MAX_HP, 25, 1, 19},
	{"core_hp3", "Core plating III", 50, 2, TD_STORE_CORE_MAX_HP, 25, 1, 20},
	{"turret1", "Sentry: SMG", 5, 2, TD_STORE_TURRET, 1, 255, TD_STORE_NONE},
	{"turret2", "Sentry: MG", 10, 2, TD_STORE_TURRET, 2, 255, 22},
	{"turret3", "Sentry: Minigun", 30, 2, TD_STORE_TURRET, 3, 255, 23},
	{"rifle_lvl1", "M14 Battle Rifle", 0, 0, TD_STORE_WEAPON_SKIN, 0, 1, TD_STORE_NONE},
	{"rifle_lvl2", "Ballista", 100, 0, TD_STORE_WEAPON_SKIN, 0, 1, 25},
	{"rifle_lvl3", "Rifolver", 250, 0, TD_STORE_WEAPON_SKIN, 0, 1, 26},
	{"smg_lvl1", "MP5K", 0, 0, TD_STORE_WEAPON_SKIN, 1, 1, TD_STORE_NONE},
	{"smg_lvl2", "AK-47", 100, 0, TD_STORE_WEAPON_SKIN, 1, 1, 28},
	{"smg_lvl3", "M4 Magpul", 250, 0, TD_STORE_WEAPON_SKIN, 1, 1, 29},
	{"shotgun_lvl2", "SPAS-12", 100, 0, TD_STORE_WEAPON_SKIN, 2, 1, TD_STORE_NONE},
	{"shotgun_lvl3", "Remington", 300, 0, TD_STORE_WEAPON_SKIN, 2, 1, 31},
	{"spade_lvl2", "Bastard Sword", 300, 0, TD_STORE_WEAPON_SKIN, 3, 1, TD_STORE_NONE},
	{"spade_lvl3", "Lightsaber", 600, 0, TD_STORE_WEAPON_SKIN, 3, 1, 33},
	{"rpg", "RPG-7", 400, 0, TD_STORE_WEAPON_SKIN, 4, 1, TD_STORE_NONE},
	{"rifle_lvl4", "SV99 Forest Camo", 500, 0, TD_STORE_WEAPON_SKIN, 0, 1, 27},
	{"smg_lvl4", "M134 Minigun", 500, 0, TD_STORE_WEAPON_SKIN, 1, 1, 30}
};

/* The coin of the horde, the source's own numbers: a grunt's bounty,
   the purse a first rise opens, and the pay of a wave, the bonus plus
   the wave's own number. */
#define TD_STORE_PER_KILL 1
#define TD_STORE_START 24
#define TD_STORE_WAVE_BONUS 10

/* The sentries' own tables, the source's own numbers: how far the gun
   looks and how often, what its word costs and what taking it down
   returns. A pillar of two real blocks the server aims and fires -
   the entity only the play upon them. */
#define TD_TURRET_MAX 32
/* A sentry's own name on the wire starts above the seats: one to
   three are a fellow's own at the table, and a gun never answers to
   a defender's name. The td_turret_ids_above_seats guard breaks the
   build the day it stops holding. */
#define TD_TURRET_ID_FIRST 4
#define TD_TURRET_RANGE 48.0f
#define TD_TURRET_SCAN 0.25
#define TD_TURRET_PLACE_RANGE 8.0f
#define TD_TURRET_PRICE_BASE 5
#define TD_TURRET_PRICE_STEP 2
#define TD_TURRET_REFUND_PCT 70
static const int td_turret_damage[3] = {2, 5, 5};
static const double td_turret_interval[3] = {0.17, 0.17, 0.066};
static const int td_turret_upgrade[2] = {10, 30};
static const unsigned td_turret_colour[3] = {0x00BE00u, 0x008C00u, 0x005000u};

static int td_zc = 0;              /* Zedcreds in hand */
static int td_zc_staked = 0;       /* the purse opens once, at the first rise */
static unsigned char td_store_level[TD_STORE_ITEMS];
static int td_gun_damage_bonus[3];/* a paid band, by gun */
static int td_max_hp_bonus = 0;
static int td_player_grenades = 3;
static int td_player_blocks = 50;
/* the store's sent state is kept per seat now, with the seat
   purses below: one purse, one shelf and one sent word a holder */

/* The person the mode hosts: one seat, the id the client already
   holds, its body the physics steps between its own reports. */
static struct {
	unsigned char team;
	unsigned char weapon;
	unsigned char blue, green, red;
	char name[TD_SERVER_MAX_NAME + 1];
	int spawned;
	int alive;
	int hp;
	int tool;
	int primary, secondary;
	double next_shot;
	td_physics_body body;
	td_physics_input input;
} td_player;

/* One walker: a body, its clocks, and the ring of prints its heels
   owe the line behind it. */
typedef struct {
	int used, alive, id, hp;
	td_physics_body body;
	td_physics_input input;
	int ahead_id;      /* the one it follows, -1 the head of its line */
	int spawn_corner;  /* the front it rose on, -1 a rover */
	unsigned net_input;
	int swing_shown;
	double swing_until;
	double next_bite, spade_at, stuck_at, dig_watch_at, detour_at;
	double pounce_at, walk_ref_at, teleport_at, free_at, born_at;
	int dig_watch_dist;
	int foot_dist, stall_windows;
	td_physics_vec3 walk_ref, stuck_ref;
	float heel_x[TD_HEEL_N], heel_y[TD_HEEL_N];
	uint32_t heel_seq[TD_HEEL_N];
	int heel_head;
	float heel_ref_x, heel_ref_y;
} td_zombie;

static td_zombie td_zombies[TD_ZOMBIE_MAX];

/* One placed gun: a pillar of two real blocks the server aims and
   fires. The blocks are the game's own map - walked on, shot at, torn
   down like any wall - and the entity is only the server's own play
   upon them. */
typedef struct {
	int used;
	unsigned char id;   /* the wire's own name for it, above the seats */
	int level;         /* 1..3: an index of the tuning tables */
	int x, y;          /* the pillar's own column */
	int z;             /* the pillar's LOWER block; the upper is z - 1 */
	int aim;           /* the walker it is on, -1 none */
	int boss_aim;      /* the ball it turns to when no walker holds */
	int locked;
	unsigned char yaw_pack, pitch_pack;
	double next_scan, next_fire;
	int spent;         /* what its builder sank into it, for the refund */
} td_turret;
static td_turret td_turrets[TD_TURRET_MAX];
static unsigned char td_turret_next_id = TD_TURRET_ID_FIRST;
static double td_turret_resend_next = 0.0;
static int td_turret_dirty = 0;

/* the horde's clock: armed at the first rise of a person - a world
   nobody defends holds no waves */
static int td_horde_armed = 0;

/* The host's own dice, the source's xorshift: seeded at the start of
   the world, never mid game. */
static uint32_t td_rng_state = 1;

static uint32_t td_rng(void) {
	td_rng_state ^= td_rng_state << 13;
	td_rng_state ^= td_rng_state >> 17;
	td_rng_state ^= td_rng_state << 5;
	return td_rng_state;
}

/* The pack's tail a corner, so the wave walks single file: the last
   one standing of a front is the next one's ahead. */
static int td_pack_tail[TD_H_SITES];

/* The world clock, seconds, the host's own. */
static double td_world_time = 0.0;
static double td_tick_last = 0.0;
static double td_update_last = 0.0;

/* The fallen rise again on the host's own clock: the respawn the
   reference schedules server-side too, the word the client never
   sends. -1 stands for "nobody waits". */
static double td_respawn_at = -1.0;
#define TD_RESPAWN_SECONDS 5.0

/* The reload's own answer, on the host's clock: the client's hand
   fills the magazine alone (2.5 s the clip guns, 0.5 s a shell),
   and when the work is done the answer pays the reserve it spent
   back in full - the magazine is the field's only limit, the
   reserve never runs dry. -1 stands for "no hand is working". */
static double td_reload_reply_at = -1.0;
static unsigned char td_reload_reply_gun = 0;
#define TD_RELOAD_TIME 2.5
#define TD_RELOAD_SHELL_STEP 0.5
#define TD_RELOAD_REPLY_MARGIN 0.25

static ENetHost* td_host = NULL;
/* Four seats at the table: the host's own client in the first, up to
   three fellow defenders behind it. A seat's number is the player id
   its StateData hands it, so every word a client speaks back already
   carries its own name - the table relays, it never rewrites. */
#define TD_COOP_MAX 4
static ENetPeer* td_seats[TD_COOP_MAX];
static unsigned char td_seat_alive[TD_COOP_MAX];
static unsigned char td_seat_blue[TD_COOP_MAX];
static unsigned char td_seat_green[TD_COOP_MAX];
static unsigned char td_seat_red[TD_COOP_MAX];
static char td_seat_name[TD_COOP_MAX][TD_SERVER_MAX_NAME + 1];

/* Every seat its own purse and shelf: the host's purse stays
   where it always was, a fellow's opens the same way at its own
   first rise. The smoke claim the store's word rides is kept per
   seat too, and the store's already-sent word with it. */
static int td_seat_zc[TD_COOP_MAX];
static int td_seat_zc_staked[TD_COOP_MAX];
static unsigned char td_seat_store_level[TD_COOP_MAX][TD_STORE_ITEMS];
static unsigned char td_seat_weapon[TD_COOP_MAX];
static unsigned char td_seat_tool[TD_COOP_MAX];
static unsigned char td_seat_primary[TD_COOP_MAX];
static double td_seat_next_shot[TD_COOP_MAX];
static int td_seat_ext_smoke[TD_COOP_MAX];
static int td_seat_ext_pie[TD_COOP_MAX];
static int td_seat_ext_teamplay[TD_COOP_MAX];
static int td_seat_ext_outfit[TD_COOP_MAX];
static unsigned char td_seat_team[TD_COOP_MAX];
static double td_seat_last_ping[TD_COOP_MAX];
static int td_store_seat_sent_any[TD_COOP_MAX];
static double td_store_seat_resend[TD_COOP_MAX];
static int td_store_seat_sent_zc[TD_COOP_MAX],
           td_store_seat_sent_wave[TD_COOP_MAX],
           td_store_seat_sent_phase[TD_COOP_MAX],
           td_store_seat_sent_core[TD_COOP_MAX],
           td_store_seat_sent_core_max[TD_COOP_MAX],
           td_store_seat_sent_weapon[TD_COOP_MAX],
           td_store_seat_sent_grenades[TD_COOP_MAX],
           td_store_seat_sent_blocks[TD_COOP_MAX];
static unsigned char td_store_seat_sent_level[TD_COOP_MAX][TD_STORE_ITEMS];

/* A fellow's own standing word: the step reports the teeth read and
   the world update says, the view it looks with, the hurt the teeth
   leave. The seats hold the ids under the walkers' own first, the
   wire's own promise, and the build breaks the day it stops
   holding. */
typedef char td_seat_ids_below_zombies[TD_COOP_MAX <= TD_ZOMBIE_ID_FIRST ? 1 : -1];
typedef char td_turret_ids_above_seats[TD_TURRET_ID_FIRST >= TD_COOP_MAX ? 1 : -1];
static int td_seat_hp[TD_COOP_MAX];
static float td_seat_pos[TD_COOP_MAX][3];
static float td_seat_ori[TD_COOP_MAX][3];
static int td_seat_pos_known[TD_COOP_MAX];
static pthread_t td_thread;
static volatile int td_running = 0;

/* The hosted map, twice: the live world - a libvxl copy of the file
   that carries the core's column and keeps every echoed build and
   dig, the ground the horde walks - and the zlib stream of that
   world, what the client's own loader expects on the wire. */
static struct libvxl_map td_world;
static int td_world_valid = 0;
static int td_world_w = 0, td_world_h = 0, td_world_d = 0;
static unsigned char* td_map_zlib = NULL;
static size_t td_map_zlib_size = 0;
static char td_map_path_current[512] = "";

/* The core: the column at the cell the map names. The z's are the
   wire's own, top-down. */
static int td_core_x = 256, td_core_y = 256;
static int td_core_ground_z = 0, td_core_top_z = 0;
static int td_core_height = 0;
static int td_core_valid = 0;
static int td_ext_smoke = 0;
static int td_ext_outfit = 0;
static int td_ext_pie = 0;
static int td_ext_teamplay = 0;
static time_t td_core_last_sent = 0;
static double td_core_alarm_at = 0.0;

/* The settings the map's own file names: the core's cell, up to ten
   spawn sites, each an x, a y and - when the file says three - the
   ground layer the site stands on. */
static int td_map_core_x = -1, td_map_core_y = -1, td_map_core_z = -1;
static int td_map_spawn_x[TD_H_SITES], td_map_spawn_y[TD_H_SITES], td_map_spawn_z[TD_H_SITES];
static int td_map_spawn_n = 0;

/* The horde's own telling, so each phase is said but once. */
static int td_horde_told = -1;
static int td_horde_wave_told = 0;
static double td_route_next = 0.0;
static double td_trail_resend_next = 0.0;
static int td_trail_sent_any[TD_H_SITES];

/* The trail's own points, a front, the last word the wire heard. */
#define TD_TRAIL_MAX 255
typedef struct {
	int x, y, z;
} td_trail_point;

static td_trail_point td_trail_sent[TD_H_SITES][TD_TRAIL_MAX];
static int td_trail_sent_n[TD_H_SITES];

/* ------------------------------------------------------------------ */
/* the wire's own little writers                                        */
/* ------------------------------------------------------------------ */

static void td_put_u32le(unsigned char* out, uint32_t v) {
	out[0] = (unsigned char)(v & 0xFF);
	out[1] = (unsigned char)((v >> 8) & 0xFF);
	out[2] = (unsigned char)((v >> 16) & 0xFF);
	out[3] = (unsigned char)((v >> 24) & 0xFF);
}

static void td_put_u16le(unsigned char* out, unsigned v) {
	out[0] = (unsigned char)(v & 0xFF);
	out[1] = (unsigned char)((v >> 8) & 0xFF);
}

static void td_put_f32le(unsigned char* out, float v) {
	memcpy(out, &v, sizeof(v));
}

static void td_put_vec3(unsigned char* out, float x, float y, float z) {
	td_put_f32le(out, x);
	td_put_f32le(out + 4, y);
	td_put_f32le(out + 8, z);
}

/* Everything the handshake, the map and the word of the world ride:
   reliable. The walkers' breathing - input bits, world updates -
   rides plain: a lost packet is the next one's business. */
static void td_send_raw(const unsigned char* data, size_t len) {
	ENetPacket* packet;
	int seat;
	if(!data || !len)
		return;
	for(seat = 0; seat < TD_COOP_MAX; ++seat) {
		if(!td_seats[seat])
			continue;
		packet = enet_packet_create(data, len, ENET_PACKET_FLAG_RELIABLE);
		if(packet)
			enet_peer_send(td_seats[seat], 0, packet);
	}
}

static void td_send_raw_unreliable(const unsigned char* data, size_t len) {
	ENetPacket* packet;
	int seat;
	if(!data || !len)
		return;
	for(seat = 0; seat < TD_COOP_MAX; ++seat) {
		if(!td_seats[seat])
			continue;
		packet = enet_packet_create(data, len, 0);
		if(packet)
			enet_peer_send(td_seats[seat], 0, packet);
	}
}

/* One seat's own word: the map's ride and the answers owed to a
   single defender, never the whole table's. */
static void td_send_seat(int seat, const unsigned char* data, size_t len) {
	ENetPacket* packet;
	if(seat < 0 || seat >= TD_COOP_MAX || !td_seats[seat] || !data || !len)
		return;
	packet = enet_packet_create(data, len, ENET_PACKET_FLAG_RELIABLE);
	if(packet)
		enet_peer_send(td_seats[seat], 0, packet);
}

/* The table's own relay: one defender's word passed to every seat
   but their own. */
static void td_relay_others(int seat, const unsigned char* data, size_t len) {
	ENetPacket* packet;
	int s;
	if(!data || !len)
		return;
	for(s = 0; s < TD_COOP_MAX; ++s) {
		if(s == seat || !td_seats[s])
			continue;
		packet = enet_packet_create(data, len, ENET_PACKET_FLAG_RELIABLE);
		if(packet)
			enet_peer_send(td_seats[s], 0, packet);
	}
}

static void td_relay_others_unreliable(int seat, const unsigned char* data, size_t len) {
	ENetPacket* packet;
	int s;
	if(!data || !len)
		return;
	for(s = 0; s < TD_COOP_MAX; ++s) {
		if(s == seat || !td_seats[s])
			continue;
		packet = enet_packet_create(data, len, 0);
		if(packet)
			enet_peer_send(td_seats[s], 0, packet);
	}
}

/* Which seat a peer holds, or -1 when the word is nobody's at the
   table. */
static int td_seat_of(const ENetPeer* peer) {
	int s;
	if(!peer)
		return -1;
	for(s = 0; s < TD_COOP_MAX; ++s)
		if(td_seats[s] == peer)
			return s;
	return -1;
}

/* Whether any fellow sits at the table behind the host. */
static int td_seat_others(void) {
	int s;
	for(s = 1; s < TD_COOP_MAX; ++s)
		if(td_seats[s])
			return 1;
	return 0;
}

static void td_flush(void) {
	if(td_host)
		enet_host_flush(td_host);
}

/* The falls, both kinds. */
static void td_kill_player(int killer_id, int kill_type);

/* The sentries: placed by the store's cards and the builder's own
   word, fired on the host's clock. */
static void td_turret_place(int level);
static void td_turret_command(const char* line);
static void td_kill_zombie(td_zombie* z, int killer_id, int kill_type);

/* The server's own line, the system chat the client centres. */
static void td_send_chat(const char* message) {	size_t len = message ? strlen(message) : 0;
	unsigned char buf[256];
	size_t pos = 0;
	if(len > 200)
		len = 200;
	buf[pos++] = PACKET_CHATMESSAGE_ID;
	buf[pos++] = PLAYER_ID_SERVER;
	buf[pos++] = CHAT_SYSTEM;
	if(len) {
		memcpy(buf + pos, message, len);
		pos += len;
	}
	td_send_raw(buf, pos);
}

/* The word that reaches one seat alone: the store's answers to a
   fellow's own commands, told to that holder only. */
static void td_send_seat_chat(int seat, const char* message) {
	size_t len = message ? strlen(message) : 0;
	unsigned char buf[256];
	size_t pos = 0;
	if(len > 200)
		len = 200;
	buf[pos++] = PACKET_CHATMESSAGE_ID;
	buf[pos++] = PLAYER_ID_SERVER;
	buf[pos++] = CHAT_SYSTEM;
	if(len) {
		memcpy(buf + pos, message, len);
		pos += len;
	}
	td_send_seat(seat, buf, pos);
}

/* ------------------------------------------------------------------ */
/* the settings file, python-lite, beside the map                       */
/* ------------------------------------------------------------------ */

static int td_is_blank(int c) {
	return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* The numbers of one [x,y(,z)] row: trimmed, comma-cut, strtod'd. */
static int td_parse_row(const char* text, size_t from, size_t till, int* out, int max) {
	int n = 0;
	size_t at = from;
	while(at <= till && n < max) {
		size_t comma = at;
		while(comma <= till && text[comma] != ',')
			++comma;
		size_t a = at, e = comma > till ? till : comma - 1;
		while(a <= e && td_is_blank((unsigned char)text[a]))
			++a;
		while(e >= a && e > at && td_is_blank((unsigned char)text[e]))
			--e;
		if(a <= e) {
			char cut[32];
			size_t take = e - a + 1;
			if(take > sizeof(cut) - 1)
				take = sizeof(cut) - 1;
			memcpy(cut, text + a, take);
			cut[take] = 0;
			out[n++] = (int)strtod(cut, NULL);
		}
		if(comma > till)
			break;
		at = comma + 1;
	}
	return n;
}

/* The settings beside the map: the same name, .txt instead of .vxl.
   A python-lite dict, read the tolerant way the source reads it -
   keys by name, values bracketed or bare, whitespace everywhere, and
   nothing fatal when a line says less than it should. The core names
   its cell; the zombie sites name up to ten cells, a pair a cell and
   a triple a ground layer besides. */
static void td_load_settings(const char* map_path) {
	char path[512];
	char* text = NULL;
	size_t len = 0;
	size_t i = 0;
	int guard = 0;

	td_map_core_x = td_map_core_y = td_map_core_z = -1;
	td_map_spawn_n = 0;

	if(!map_path || !map_path[0])
		return;
	{
		size_t n = strlen(map_path);
		if(n < 5 || strcmp(map_path + n - 4, ".vxl") != 0)
			return;
		if(n + 1 > sizeof(path))
			return;
		memcpy(path, map_path, n);
		memcpy(path + n - 4, ".txt", 5);
	}
	text = (char*)file_load_sized(path, &len);
	if(!text || !len) {
		free(text);
		return;
	}

	while(i < len && guard++ < 4096) {
		/* the next key: a word, then a colon - the file may quote
		   the word and may space it away from its colon */
		size_t ks = i;
		while(i < len && text[i] != ':' && text[i] != '}' && !td_is_blank((unsigned char)text[i]))
			++i;
		if((i >= len || text[i] != ':') && i < len) {
			/* blanks may stand between the word and its colon */
			size_t probe = i;
			while(probe < len && td_is_blank((unsigned char)text[probe]))
				++probe;
			if(probe < len && text[probe] == ':')
				i = probe;
		}
		if(i >= len || text[i] != ':') {
			/* not a key: skip to the next word's edge - the edge
			   may be the dict's closing brace, and the walk must
			   always move, or the guard burns for nothing */
			while(i < len && text[i] != ',' && text[i] != '}' && td_is_blank((unsigned char)text[i]))
				++i;
			if(i < len)
				++i;
			continue;
		}
		{
			char key[64];
			size_t kn = i - ks;
			size_t k0 = 0;
			size_t kend;
			size_t vstart;
			if(kn > sizeof(key) - 1)
				kn = sizeof(key) - 1;
			memcpy(key, text + ks, kn);
			key[kn] = 0;
			/* the file quotes its keys and spaces them away from
			   their colon: 'core_position' : [x, y, z] */
			while(k0 < kn && (td_is_blank((unsigned char)key[k0]) || key[k0] == '\'' || key[k0] == '"'))
				++k0;
			kend = kn;
			while(kend > k0 && (td_is_blank((unsigned char)key[kend - 1]) || key[kend - 1] == '\'' || key[kend - 1] == '"'))
				--kend;
			memmove(key, key + k0, kend - k0);
			key[kend - k0] = 0;
			++i; /* the colon */
			while(i < len && td_is_blank((unsigned char)text[i]))
				++i;
			vstart = i;
			/* the value runs to the comma that ends it - a bracketed
			   value runs to its own closing bracket, commas and all */
			if(i < len && text[i] == '[') {
				int depth = 0;
				while(i < len) {
					if(text[i] == '[') {
						++depth;
					} else if(text[i] == ']') {
						--depth;
						if(depth == 0) {
							++i;
							break;
						}
					}
					++i;
				}
				while(i < len && text[i] != ',' && text[i] != '}' && td_is_blank((unsigned char)text[i]))
					++i;
			} else {
				while(i < len && text[i] != ',' && text[i] != '}')
					++i;
			}

			if(strcmp(key, "core_position") == 0 || strcmp(key, "core") == 0) {
				int v[3];
				/* the value's own brackets are its skin, not its
				   numbers: [52, 267, 56] parses as 52, 267, 56 */
				size_t a = vstart;
				size_t e = i > vstart ? i - 1 : vstart;
				int n;
				if(a <= e && text[a] == '[')
					++a;
				if(a <= e && text[e] == ']')
					--e;
				n = td_parse_row(text, a, e, v, 3);
				if(n >= 2) {
					td_map_core_x = v[0];
					td_map_core_y = v[1];
					td_map_core_z = n >= 3 ? v[2] : -1;
				}
			} else if(strcmp(key, "zombie_spawn_position") == 0) {
				/* the list of sites: [[x,y(,z)], ...] */
				size_t at = vstart;
				while(at < i && td_map_spawn_n < TD_H_SITES) {
					int v[3];
					int n;
					size_t open = at;
					while(open < i && text[open] != '[')
						++open;
					if(open >= i)
						break;
					{
						size_t shut = open + 1;
						while(shut < i && text[shut] != ']')
							++shut;
						if(shut >= i)
							break;
						n = td_parse_row(text, open + 1, shut - 1, v, 3);
						if(n >= 2) {
							td_map_spawn_x[td_map_spawn_n] = v[0];
							td_map_spawn_y[td_map_spawn_n] = v[1];
							td_map_spawn_z[td_map_spawn_n] = n >= 3 ? v[2] : -1;
							++td_map_spawn_n;
						}
						at = shut + 1;
					}
				}
			}
			/* past the value: the comma or the brace */
			if(i < len && text[i] == ',')
				++i;
		}
	}

	/* the cells the file names are held inside the map, the source's
	   own clamps - the border two blocks wide is nobody's ground */
	if(td_map_core_x >= 0) {
		if(td_map_core_x < 2) td_map_core_x = 2;
		if(td_map_core_x > 509) td_map_core_x = 509;
		if(td_map_core_y < 2) td_map_core_y = 2;
		if(td_map_core_y > 509) td_map_core_y = 509;
		if(td_map_core_z != -1 && (td_map_core_z < 1 || td_map_core_z > 62))
			td_map_core_z = -1;
	}
	for(int c = 0; c < td_map_spawn_n; ++c) {
		if(td_map_spawn_x[c] < 2) td_map_spawn_x[c] = 2;
		if(td_map_spawn_x[c] > 509) td_map_spawn_x[c] = 509;
		if(td_map_spawn_y[c] < 2) td_map_spawn_y[c] = 2;
		if(td_map_spawn_y[c] > 509) td_map_spawn_y[c] = 509;
		if(td_map_spawn_z[c] != -1 && (td_map_spawn_z[c] < 1 || td_map_spawn_z[c] > 62))
			td_map_spawn_z[c] = -1;
	}

	free(text);
}

/* ------------------------------------------------------------------ */
/* the core: the column, its zone, and the words that carry it         */
/* ------------------------------------------------------------------ */

/* The core's own ground: a sphere of TD_CORE_ZONE_RADIUS voxels around
   the column, counted from the plane its top stands on. Builds and
   digs inside it are vetoed in silence - no echo, so no paint on the
   client either - exactly as the source vetoes them. */
static int td_core_zone_cell(int x, int y, int z) {
	if(!td_core_valid)
		return 0;
	{
		int dx = x - td_core_x;
		int dy = y - td_core_y;
		int dz = 0;
		if(z < td_core_top_z)
			dz = td_core_top_z - z;
		if(z > td_core_ground_z - 1)
			dz = z - (td_core_ground_z - 1);
		return dx * dx + dy * dy + dz * dz <= TD_CORE_ZONE_RADIUS * TD_CORE_ZONE_RADIUS;
	}
}

/* The core's own column: the one cell the marker stands on, and the
   whole height of it - the spade and the blast hold their hands. */
static int td_core_column_cell(int x, int y, int z) {
	if(!td_core_valid)
		return 0;
	if(x != td_core_x || y != td_core_y)
		return 0;
	return z > td_core_top_z && z < td_core_ground_z;
}

/* The smoke's fifth sub: the cell the column stands on and the plane
   of its top, so the flag a client draws from its StateData and the
   flag a client hears about mid game are the same flag. */
static void td_send_core(void) {
	unsigned char core[7];
	if(!td_core_valid)
		return;
	core[0] = SMOKE_PACKET_ID;
	core[1] = SMOKE_SUB_CORE;
	td_put_u16le(core + 2, (unsigned)td_core_x);
	td_put_u16le(core + 4, (unsigned)td_core_y);
	core[6] = (unsigned char)td_core_top_z;
	td_send_raw(core, sizeof(core));
}

/* The core's column, the source's own build: two violet blocks on a
   foot the settings name - the layer the word names is the core's own
   foot block, the rock below it its ground - or three on the top of
   unnamed ground, the nearest land ring by ring when the named cell
   is open air or water. The column is built into the world the
   client is served, so the map itself carries the objective. */
static void td_build_core(void) {
	uint32_t top[2];
	int found = 0;
	int ground = 0;
	int height;

	td_core_valid = 0;
	if(td_map_core_x >= 0) {
		td_core_x = td_map_core_x;
		td_core_y = td_map_core_y;
		if(td_map_core_z >= 1 && td_map_core_z <= 62) {
			/* the settings name the column's own foot block:
			   two violet blocks upon it, the rock below its
			   ground - the source's own build, no search */
			ground = td_map_core_z + 1;
			height = 2;
			for(int k = 1; k <= height; ++k)
				libvxl_map_set(&td_world, td_core_x, td_core_y, ground - k, 0x7F3080FFu);
			td_core_ground_z = ground;
			td_core_height = height;
			td_core_top_z = ground - height;
			td_core_valid = 1;
			return;
		}
	} else {
		td_core_x = 256;
		td_core_y = 256;
	}

	/* unnamed ground: the top of the column at the map's heart - the
	   nearest land, ring by ring, when the heart itself is open air or
	   water - and three blocks upon whatever fits of the shelf */
	found = libvxl_map_gettop(&td_world, td_core_x, td_core_y, top);
	for(int r = 1; !found && r <= 64; ++r) {
		for(int dx = -r; !found && dx <= r; ++dx) {
			for(int dy = -r; !found && dy <= r; ++dy) {
				if(dx > -r && dx < r && dy > -r && dy < r)
					continue; /* the ring alone */
				{
					int x = td_core_x + dx;
					int y = td_core_y + dy;
					if(x < 0 || y < 0 || x >= td_world_w || y >= td_world_h)
						continue;
					if(libvxl_map_gettop(&td_world, x, y, top)) {
						td_core_x = x;
						td_core_y = y;
						found = 1;
					}
				}
			}
		}
	}
	if(!found)
		return; /* an open map with no land: no core this start */
	ground = (int)top[1];
	height = 3;
	if(ground < height)
		height = ground; /* a shallow shelf: the column stands what fits */
	if(height < 1)
		return;
	for(int k = 1; k <= height; ++k)
		libvxl_map_set(&td_world, td_core_x, td_core_y, ground - k, 0x7F3080FFu);
	td_core_ground_z = ground;
	td_core_height = height;
	td_core_top_z = ground - height;
	td_core_valid = 1;
}

/* ------------------------------------------------------------------ */
/* the map transfer and the state that ends it                          */
/* ------------------------------------------------------------------ */

/* The whole map transfer plus the state that ends it, in the order
   the client's readers accept. StateData, CTF flavour: the source's
   own plates - fog 0x80E8FF, the builders Blue 0x0000C4, the horde
   Zombies 0x1B5E20 - and the union that points the client's own
   intel and tent drawings at the core. */
static void td_send_map_and_state(int seat) {
	unsigned char handshake[5];
	unsigned char version_get[1] = {PACKET_VERSIONGET_ID};
	unsigned char map_start[5];
	unsigned char chunk[1 + TD_SERVER_MAP_CHUNK];
	unsigned char state[1 + 31 + 52];
	size_t pos = 0;
	size_t offset = 0;

	handshake[0] = PACKET_HANDSHAKEINIT_ID;
	td_put_u32le(handshake + 1, 0);
	td_send_seat(seat, handshake, sizeof(handshake));
	td_send_seat(seat, version_get, sizeof(version_get));

	map_start[0] = PACKET_MAPSTART_ID;
	td_put_u32le(map_start + 1, (uint32_t)td_map_zlib_size);
	td_send_seat(seat, map_start, sizeof(map_start));

	while(offset < td_map_zlib_size) {
		size_t take = td_map_zlib_size - offset;
		if(take > TD_SERVER_MAP_CHUNK)
			take = TD_SERVER_MAP_CHUNK;
		chunk[0] = PACKET_MAPCHUNK_ID;
		memcpy(chunk + 1, td_map_zlib + offset, take);
		td_send_seat(seat, chunk, 1 + take);
		offset += take;
	}

	state[pos++] = PACKET_STATEDATA_ID;
	state[pos++] = (unsigned char)seat; /* the seat's own name at the table */
	state[pos++] = 0xFF; /* fog 0x80E8FF: blue, green, red */
	state[pos++] = 0xE8;
	state[pos++] = 0x80;
	state[pos++] = 0xC4; /* team 1 "Blue": the wire's blue is the byte's first */
	state[pos++] = 0x00;
	state[pos++] = 0x00;
	state[pos++] = 0x20; /* team 2 "Zombies": 0x1B5E20 */
	state[pos++] = 0x5E;
	state[pos++] = 0x1B;
	memset(state + pos, 0, 10);
	memcpy(state + pos, "Blue", 4);
	pos += 10;
	memset(state + pos, 0, 10);
	memcpy(state + pos, "Zombies", 7);
	pos += 10;
	state[pos++] = GAMEMODE_CTF;
	/* the CTF book, 52 bytes: nothing scored, ten captures no one
	   reaches, nobody holding an intel. The builders' intel stands
	   on the column's top plane and their tent one plank above it,
	   so the client draws the objective at the core itself; the
	   horde's intel and base stay buried under the bedrock. */
	state[pos++] = 0; /* team 1's score */
	state[pos++] = 0; /* team 2's score */
	state[pos++] = 10; /* the capture limit, never reached */
	state[pos++] = 0; /* nobody holds an intel */
	if(td_core_valid) {
		td_put_f32le(state + pos, (float)td_core_x + 0.5F);
		td_put_f32le(state + pos + 4, (float)td_core_y + 0.5F);
		td_put_f32le(state + pos + 8, (float)td_core_top_z);
		td_put_f32le(state + pos + 12, (float)td_core_x + 0.5F);
		td_put_f32le(state + pos + 16, (float)td_core_y + 0.5F);
		td_put_f32le(state + pos + 20, 62.9F);
		td_put_f32le(state + pos + 24, (float)td_core_x + 0.5F);
		td_put_f32le(state + pos + 28, (float)td_core_y + 0.5F);
		td_put_f32le(state + pos + 32, (float)td_core_top_z + 1.0F);
		td_put_f32le(state + pos + 36, (float)td_core_x + 0.5F);
		td_put_f32le(state + pos + 40, (float)td_core_y + 0.5F);
		td_put_f32le(state + pos + 44, 62.9F);
	} else {
		memset(state + pos, 0, 48);
	}
	pos += 48;
	td_send_seat(seat, state, pos);

	td_flush();
}

/* ------------------------------------------------------------------ */
/* the person: spawn, state, and the word of the world to it            */
/* ------------------------------------------------------------------ */

/* pyspades get_random_location: a land column in the box, on its
   top. The source's own VoxelMap::random_point - a column whose
   layer 62 stands solid is land, and a box without any still
   hands a roll out. */
static void td_random_location(int x1, int y1, int x2, int y2, int* ox, int* oy) {
	int land = 0;
	int i, j;
	int pick;

	if(x1 < 0) x1 = 0;
	if(y1 < 0) y1 = 0;
	if(x2 > 511) x2 = 511;
	if(y2 > 511) y2 = 511;
	for(i = x1; i < x2; ++i)
		for(j = y1; j < y2; ++j)
			if(libvxl_map_issolid(&td_world, i, j, 62))
				++land;
	if(land == 0) {
		*ox = x1 + (int)(td_rng() % (unsigned)(x2 - x1 > 0 ? x2 - x1 : 1));
		*oy = y1 + (int)(td_rng() % (unsigned)(y2 - y1 > 0 ? y2 - y1 : 1));
		return;
	}
	pick = (int)(td_rng() % (unsigned)land);
	for(i = x1; i < x2; ++i)
		for(j = y1; j < y2; ++j) {
			if(!libvxl_map_issolid(&td_world, i, j, 62))
				continue;
			if(pick == 0) {
				*ox = i;
				*oy = j;
				return;
			}
			--pick;
		}
}

/* A defender's rise: a random column in a ring around the core,
   rerolled every respawn, kept 30 blocks off every standing zombie
   where the map allows. The ring widens until a clean column is
   found; a map pressed on every side stands the last roll anyway.
   The source's own defender_spawn, to the letter. */
static void td_defender_spawn(float* ox, float* oy, float* oz) {
	const float keep = 30.0F;  /* blocks off a standing zombie */
	const int first_ring = 50; /* blocks out from the core */
	const int ring_rolls = 16; /* rolls a ring, then it widens */
	uint32_t top[2] = {0, 0};
	int x = 0, y = 0;
	int radius;

	for(radius = first_ring; radius < 600; radius += 25) {
		const int reach = radius;
		int x1 = td_core_x - reach, y1 = td_core_y - reach;
		int x2 = td_core_x + reach, y2 = td_core_y + reach;
		int roll;

		if(x1 < 0) x1 = 0;
		if(y1 < 0) y1 = 0;
		if(x2 > 511) x2 = 511;
		if(y2 > 511) y2 = 511;
		for(roll = 0; roll < ring_rolls; ++roll) {
			int clean = 1;
			int k;

			td_random_location(x1, y1, x2, y2, &x, &y);
			(void)libvxl_map_gettop(&td_world, x, y, top);
			for(k = 0; k < TD_ZOMBIE_MAX; ++k) {
				const td_zombie* z = &td_zombies[k];
				float dx, dy;

				if(!z->used || !z->alive)
					continue;
				dx = z->body.pos.x - (float)x;
				dy = z->body.pos.y - (float)y;
				if(dx * dx + dy * dy < keep * keep) {
					clean = 0;
					break;
				}
			}
			if(clean) {
				*ox = (float)x + 0.5F;
				*oy = (float)y + 0.5F;
				*oz = (float)top[1] - 2.4F;
				return;
			}
		}
	}
	/* the whole map pressed: the core's own ground stands in */
	td_random_location(td_core_x - 2, td_core_y - 2, td_core_x + 3, td_core_y + 3, &x, &y);
	(void)libvxl_map_gettop(&td_world, x, y, top);
	*ox = (float)x + 0.5F;
	*oy = (float)y + 0.5F;
	*oz = (float)top[1] - 2.4F;
}

/* The join answered: the colour first, then the spawn. A person
   stands where the source's own reroll plants a defender, and the
   horde is armed at the first of them - the walkers' clock
   starts when there is somebody to walk at. */
static void td_spawn_player(void) {
	unsigned char color[5];
	unsigned char create[1 + 3 + 12 + TD_SERVER_MAX_NAME + 1];
	size_t pos = 0;
	float x = 256.0F, y = 256.0F, z = 3.0F;
	/* the bench: the word the person wore (255) seats them - the
	   body does not rise, the CreatePlayer carries the word and a
	   place to watch from (the reference parks its bench at the
	   map's corner; the seat the person last stood in sees the
	   field they defended) */
	const int bench = td_player.team == TD_TEAM_SPECTATOR;

	if(bench && td_player.spawned) {
		x = td_player.body.pos.x;
		y = td_player.body.pos.y;
		z = td_player.body.pos.z;
	}
	if(!bench && td_core_valid)
		td_defender_spawn(&x, &y, &z);

	color[0] = PACKET_SETCOLOR_ID;
	color[1] = 0;
	color[2] = td_player.blue;
	color[3] = td_player.green;
	color[4] = td_player.red;
	td_send_raw(color, sizeof(color));

	create[pos++] = PACKET_CREATEPLAYER_ID;
	create[pos++] = 0; /* the person's own id */
	create[pos++] = td_player.weapon;
	create[pos++] = td_player.team;
	td_put_vec3(create + pos, x, y, z);
	pos += 12;
	{
		size_t name_len = strlen(td_player.name);
		memcpy(create + pos, td_player.name, name_len);
		pos += name_len;
		create[pos++] = 0;
	}
	td_send_raw(create, pos);

	td_player.spawned = 1;
	if(bench) {
		td_player.alive = 0;
		/* a rise the clock still owed is owed no more: the bench
		   is not a respawn countdown away from the field */
		td_respawn_at = -1.0;
		td_physics_input_clear(&td_player.input);
		td_flush();
		return;
	}
	td_player.alive = 1;
	td_player.hp = 100;
	td_player.tool = TD_TOOL_WEAPON;
	memset(&td_player.body, 0, sizeof(td_player.body));
	td_player.body.pos.x = x;
	td_player.body.pos.y = y;
	td_player.body.pos.z = z;
	td_player.body.eye = td_player.body.pos;
	td_player.body.ori.x = 1.0F;
	td_player.body.ori.y = 0.0F;
	td_player.body.ori.z = 0.0F;
	td_player.body.since_climb = 1e9f;
	td_physics_input_clear(&td_player.input);
	td_flush();

	/* the horde's clock: armed at the first rise of a person, never
	   before - a world nobody defends holds no waves */
	if(td_horde_running() && !td_horde_armed) {
		td_horde_armed = 1;
		td_horde_restart(td_world_time);
	}

	/* the purse opens once, at the first rise: the opening hand of
	   the economy, and the ladder's free rungs with it - the dresses
	   that cost nothing are owned by all, so a defender who never
	   opens the store still wears one */
	if(!td_zc_staked) {
		char text[96];
		td_zc_staked = 1;
		td_zc = TD_STORE_START;
		td_store_level[25] = 1; /* rifle_lvl1: the rifle's own first dress */
		td_store_level[28] = 1; /* smg_lvl1: the SMG's own first dress */
		snprintf(text, sizeof(text), "%d Zedcreds in hand.", td_zc);
		td_send_chat(text);
	}
}

/* The person's own fall and hurts: SetHP, the word the client takes
   as its own health's echo. A source position tells it; nothing
   here does unless the world itself did the hurt. */
static void td_set_player_hp(int value, int kill_type, float sx, float sy, float sz) {
	unsigned char buf[1 + 1 + 1 + 12];
	if(value < 0)
		value = 0;
	/* the store's own plating: the ceiling the tough skin cards raise */
	if(value > 100 + td_max_hp_bonus)
		value = 100 + td_max_hp_bonus;
	td_player.hp = value;
	if(td_player.hp <= 0) {
		td_kill_player(-1, kill_type);
		return;
	}
	buf[0] = PACKET_SETHP_ID;
	buf[1] = (unsigned char)td_player.hp;
	buf[2] = kill_type == TD_KILL_FALL ? 0 : 1;
	td_put_vec3(buf + 3, sx, sy, sz);
	td_send_raw(buf, sizeof(buf));
}

/* ------------------------------------------------------------------ */
/* the walkers: their slots, their spawn, their fall                    */
/* ------------------------------------------------------------------ */

/* The number of the next heel print: from one, so a zero marks an
   empty slot and never a print. */
static uint32_t td_heel_stamp(void) {
	static uint32_t n = 0;
	if(++n == 0)
		n = 1;
	return n;
}

static td_zombie* td_zombie_by_id(int id) {
	if(id < TD_ZOMBIE_ID_FIRST || id > TD_ZOMBIE_ID_LAST)
		return NULL;
	if(!td_zombies[id - TD_ZOMBIE_ID_FIRST].used)
		return NULL;
	return &td_zombies[id - TD_ZOMBIE_ID_FIRST];
}

static td_zombie* td_zombie_slot(void) {
	for(int k = 0; k < TD_ZOMBIE_MAX; ++k)
		if(!td_zombies[k].used)
			return &td_zombies[k];
	return NULL;
}

/* A zombie wears its face: told at once to a client that claimed the
   outfits, the plain Zombie the aosprotocol's fourteenth theme
   numbers 64 - the client draws ZombieGrunt1 to 3 by player id, so a
   horde has three faces. */
static void td_dress_zombie(int id) {
	unsigned char outfit[4];
	outfit[0] = TD_PACKET_SETOUTFIT_ID;
	outfit[1] = 0; /* Set Outfit */
	outfit[2] = (unsigned char)id;
	outfit[3] = TD_OUTFIT_ZOMBIE;
	if(td_ext_outfit)
		td_send_raw(outfit, sizeof(outfit));
}

/* The walker's rise: the wire's own whole word - the CreatePlayer
   with the team the clients read as the undead, the spade its hands
   are drawn by, its face for the clients that know faces - and the
   body the physics seats where the wave placed it. Its line: the
   tail of its corner, single file the source keeps. */
static void td_spawn_zombie(const td_horde_spawn_at* at) {
	unsigned char create[1 + 3 + 12 + 7];
	unsigned char tool[3];
	td_zombie* z = td_zombie_slot();
	size_t pos = 0;
	td_zombie* tail = NULL;
	float x = (float)at->x + 0.5F;
	float y = (float)at->y + 0.5F;
	float zpos = (float)at->z - 2.4F;

	if(!z)
		return;
	memset(z, 0, sizeof(*z));
	z->used = 1;
	z->alive = 1;
	z->hp = 100;
	z->id = TD_ZOMBIE_ID_FIRST + (int)(z - td_zombies);
	z->spawn_corner = at->corner >= 0 ? at->corner : -1;
	if(z->spawn_corner >= 0 && z->spawn_corner < TD_H_SITES) {
		if(td_pack_tail[z->spawn_corner] >= 0) {
			td_zombie* t = td_zombie_by_id(td_pack_tail[z->spawn_corner]);
			if(t && t->alive)
				tail = t;
		}
		td_pack_tail[z->spawn_corner] = z->id;
	}
	z->ahead_id = tail ? tail->id : -1;
	z->spade_at = -1e9;
	z->stuck_at = -1.0;
	z->dig_watch_at = -1.0;
	z->detour_at = -1.0;
	z->pounce_at = -1e9;
	z->teleport_at = -1e9;
	z->foot_dist = -1;
	z->born_at = td_world_time;
	z->body.pos.x = x;
	z->body.pos.y = y;
	z->body.pos.z = zpos;
	z->body.eye = z->body.pos;
	z->body.ori.x = -1.0F; /* the horde faces the builders */
	z->body.ori.y = 0.0F;
	z->body.ori.z = 0.0F;
	z->body.since_climb = 1e9f;
	z->walk_ref = z->body.pos;
	z->walk_ref_at = td_world_time;
	z->stuck_ref = z->body.pos;

	pos = 0;
	create[pos++] = PACKET_CREATEPLAYER_ID;
	create[pos++] = (unsigned char)z->id;
	create[pos++] = 0; /* no gun in the dead's hands */
	create[pos++] = 1; /* the horde's own team */
	td_put_vec3(create + pos, x, y, zpos);
	pos += 12;
	memcpy(create + pos, "Zombie", 6);
	pos += 6;
	create[pos++] = 0;
	td_send_raw(create, pos);

	tool[0] = PACKET_SETTOOL_ID;
	tool[1] = (unsigned char)z->id;
	tool[2] = TD_TOOL_SPADE;
	td_send_raw(tool, sizeof(tool));

	td_dress_zombie(z->id);
	td_flush();
}

/* The swing the clients animate: the teeth and the spade's stroke,
   shown as the WeaponInput the walker's own client would send. */
static void td_show_swing(td_zombie* z, double span) {
	unsigned char buf[3];
	if(z->swing_shown)
		return;
	z->swing_shown = 1;
	z->swing_until = td_world_time + span;
	buf[0] = PACKET_WEAPONINPUT_ID;
	buf[1] = (unsigned char)z->id;
	buf[2] = 1;
	td_send_raw_unreliable(buf, sizeof(buf));
}

/* A walker down: the wire's KillAction - its slot freed, never a
   respawn - and the pack's line handed over the source's way: whoever
   followed it follows whoever it followed. */
static void td_kill_zombie(td_zombie* z, int killer_id, int kill_type) {
	unsigned char buf[5];
	double delay = 2.0;
	if(!z->used || !z->alive)
		return;
	td_horde_on_zombie_killed();
	/* a walker down pays its bounty to the hand that felled it, and
	   nothing to a fall of its own */
	if(killer_id >= 0)
		td_zc += TD_STORE_PER_KILL;
	{
		const int fallen_ahead = z->ahead_id;
		for(int k = 0; k < TD_ZOMBIE_MAX; ++k) {
			td_zombie* q = &td_zombies[k];
			if(q->used && q->alive && q->ahead_id == z->id)
				q->ahead_id = fallen_ahead;
		}
		z->ahead_id = -1;
	}
	z->alive = 0;
	buf[0] = PACKET_KILLACTION_ID;
	buf[1] = (unsigned char)z->id;
	buf[2] = (unsigned char)(killer_id >= 0 ? killer_id : z->id);
	buf[3] = (unsigned char)kill_type;
	buf[4] = (unsigned char)((int)delay + 1);
	td_send_raw(buf, sizeof(buf));
	z->free_at = td_world_time + delay;
}

/* The person down: the wire's KillAction, the respawn three seconds
   the client counts itself, and the world holds the seat until its
   EXISTINGPLAYER says the client sat back down. */
static void td_kill_player(int killer_id, int kill_type) {
	unsigned char buf[5];
	if(!td_player.alive)
		return;
	td_player.alive = 0;
	td_player.hp = 0;
	buf[0] = PACKET_KILLACTION_ID;
	buf[1] = 0;
	buf[2] = (unsigned char)(killer_id >= 0 ? killer_id : 0);
	buf[3] = (unsigned char)kill_type;
	buf[4] = (unsigned char)((int)TD_RESPAWN_SECONDS + 1);
	td_send_raw(buf, sizeof(buf));
	td_flush();
	/* the seat rises again on the host's own clock, the reference's
	   own way: the client counts the coin, the server keeps the word */
	td_respawn_at = td_world_time + TD_RESPAWN_SECONDS;
}

/* A fellow's own hurts: the same teeth the host feels, told to that
   seat's HUD alone; the bite that empties it is told to the whole
   table, and the seat's own client counts its coin and sits back
   down with its own EXISTINGPLAYER. */
static void td_seat_bite(int seat, td_zombie* z) {
	unsigned char buf[1 + 1 + 1 + 12];
	td_seat_hp[seat] -= 34;
	if(td_seat_hp[seat] <= 0) {
		unsigned char kill[5];
		td_seat_alive[seat] = 0;
		td_seat_hp[seat] = 0;
		kill[0] = PACKET_KILLACTION_ID;
		kill[1] = (unsigned char)seat;
		kill[2] = (unsigned char)z->id;
		kill[3] = TD_KILL_MELEE;
		kill[4] = (unsigned char)((int)TD_RESPAWN_SECONDS + 1);
		td_send_raw(kill, sizeof(kill));
		td_flush();
		return;
	}
	buf[0] = PACKET_SETHP_ID;
	buf[1] = (unsigned char)td_seat_hp[seat];
	buf[2] = 1;
	td_put_vec3(buf + 3, z->body.pos.x, z->body.pos.y, z->body.pos.z);
	td_send_seat(seat, buf, sizeof(buf));
}

/* The fallen keep their slot a moment so their fall is seen, then
   the rest of the wave may have it. */
static void td_free_dead_zombies(void) {
	for(int k = 0; k < TD_ZOMBIE_MAX; ++k) {
		td_zombie* z = &td_zombies[k];
		if(z->used && !z->alive && td_world_time >= z->free_at)
			memset(z, 0, sizeof(*z));
	}
}

/* The person's position, as told by the client's own report: taken
   as sent, at any rate - there is no internet between the client
   and here. */
static void td_on_position(const unsigned char* body, size_t len) {
	float v[3];
	if(len < 12 || !td_player.alive)
		return;
	memcpy(v, body, sizeof(v));
	if(!isfinite(v[0]) || !isfinite(v[1]) || !isfinite(v[2]))
		return;
	td_player.body.pos.x = v[0];
	td_player.body.pos.y = v[1];
	td_player.body.pos.z = v[2];
	td_player.body.eye = td_player.body.pos;
}

static void td_on_orientation(const unsigned char* body, size_t len) {
	float v[3];
	float l;
	if(len < 12)
		return;
	memcpy(v, body, sizeof(v));
	l = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
	if(!isfinite(l) || l < 1e-4f)
		return;
	td_player.body.ori.x = v[0] / l;
	td_player.body.ori.y = v[1] / l;
	td_player.body.ori.z = v[2] / l;
}

/* ------------------------------------------------------------------ */
/* the walkers' memory: the prints of the heels                         */
/* ------------------------------------------------------------------ */

/* A print stepped past at this width of its side is trodden too. The
   plane is drawn between the print's neighbours in the walk, as far
   as the ring still holds either. */
static int td_trodden_beside(const td_zombie* a, int slot, float x, float y) {
	static const float kPrintShoulder = 1.0F;
	const uint32_t s = a->heel_seq[slot];
	const int before = (slot + TD_HEEL_N - 1) % TD_HEEL_N;
	const int after = (slot + 1) % TD_HEEL_N;
	int has_before = a->heel_seq[before] != 0 && a->heel_seq[before] < s;
	int has_after = a->heel_seq[after] != 0 && a->heel_seq[after] > s;
	float ax, ay, bx, by, dx, dy, n, rx, ry, lat;
	if(!has_before && !has_after)
		return 0;
	ax = a->heel_x[slot];
	ay = a->heel_y[slot];
	bx = ax;
	by = ay;
	if(has_before) {
		ax = a->heel_x[before];
		ay = a->heel_y[before];
	}
	if(has_after) {
		bx = a->heel_x[after];
		by = a->heel_y[after];
	}
	dx = bx - ax;
	dy = by - ay;
	n = sqrtf(dx * dx + dy * dy);
	if(n < 1e-3F)
		return 0;
	rx = x - a->heel_x[slot];
	ry = y - a->heel_y[slot];
	if(rx * dx + ry * dy <= 0.0F)
		return 0; /* not past it yet */
	lat = fabsf(rx * dy - ry * dx) / n;
	return lat < kPrintShoulder;
}

/* The next print the follower owes a step to: the oldest print of the
   one ahead its own feet have not stood on yet, -1 nothing owed. */
static int td_ahead_print(const td_zombie* a, float x, float y) {
	static const float kPrintTouch = 0.7F;
	int chosen = -1;
	float nearer_later = -1.0F;
	for(int k = 0; k < TD_HEEL_N; ++k) {
		const int slot = (a->heel_head + TD_HEEL_N - 1 - k) % TD_HEEL_N;
		const uint32_t s = a->heel_seq[slot];
		float ddx, ddy, d2;
		if(s == 0)
			continue; /* an empty slot is no print */
		ddx = a->heel_x[slot] - x;
		ddy = a->heel_y[slot] - y;
		d2 = ddx * ddx + ddy * ddy;
		if(d2 >= kPrintTouch * kPrintTouch && !td_trodden_beside(a, slot, x, y) &&
		   (nearer_later < 0.0F || nearer_later >= d2))
			chosen = slot; /* nothing later lies nearer: still owed */
		nearer_later = nearer_later < 0.0F ? d2 : (d2 < nearer_later ? d2 : nearer_later);
	}
	return chosen;
}

/* A walker that walks out of the pack hands its line over, so the
   single file of the waves keeps both its shape and its road. */
static void td_hand_pack_over(td_zombie* p) {
	const int hand = p->ahead_id;
	for(int k = 0; k < TD_ZOMBIE_MAX; ++k) {
		td_zombie* q = &td_zombies[k];
		if(!q->used || !q->alive)
			continue;
		if(q->ahead_id != p->id)
			continue;
		q->ahead_id = hand;
	}
	if(p->spawn_corner >= 0 && p->spawn_corner < TD_H_SITES &&
	   td_pack_tail[p->spawn_corner] == p->id)
		td_pack_tail[p->spawn_corner] = hand;
	p->ahead_id = -1;
}

/* The crossing the field prices one jump is taken as one jump: the
   plain hop with a walk behind it mounts the lip of two the way any
   player mounts it, tick after tick, the flight its own cadence. */
static void td_vault_crossing(td_zombie* p, int fz, int tz, float gap) {
	static const float kVaultReach = 1.5F;
	if(fz - tz != TD_H_WALK_CLIMB)
		return;
	if(gap > kVaultReach)
		return;
	if(p->body.airborne)
		return;
	p->input.jump = 1;
}

/* ------------------------------------------------------------------ */
/* the spade's lead: the dig walk's advice for the pinned              */
/* ------------------------------------------------------------------ */

/* One stroke of the spade: the cell comes off the map, the wire and
   the horde's field both told, the world kept true. */
static void td_spade_cell(td_zombie* z, int x, int y, int zz) {
	unsigned char buf[1 + 1 + 1 + 12];
	buf[0] = PACKET_BLOCKACTION_ID;
	buf[1] = (unsigned char)z->id;
	buf[2] = TD_DESTROY_BLOCK;
	td_put_u32le(buf + 3, (uint32_t)x);
	td_put_u32le(buf + 7, (uint32_t)y);
	td_put_u32le(buf + 11, (uint32_t)zz);
	td_send_raw(buf, sizeof(buf));
	if(td_world_valid && x >= 0 && x < td_world_w && y >= 0 && y < td_world_h && zz >= 0 && zz < td_world_d)
		libvxl_map_setair(&td_world, x, y, zz);
	td_horde_map_edit(x, y, zz, 0);
}

/* The spade's lead, the source's own: the dig walk's advice, for a
   walker the legs' walk has no honest word for - `leg_led` is that
   word. THE ROAD IS THE ROAD: the spade is a rescue and only that -
   the licence of the pinned, the watch of the milling, the weighing
   of the detour, and the grip of work a stroke already begun holds.
   The lane the stroke cuts runs three wide, the flight a stair of
   rooms the dead walk under and hop two more over, and the core's
   own column and ground are never touched. */
static int td_dig_lead(td_zombie* p, int leg_led) {
	static const double kStuckDigWindup = 2.0;
	static const double kDigWatchSeconds = 8.0;
	static const double kDigDetourSeconds = 2.0;
	static const double kDigStaySeconds = 2.0;
	static const int kDigDetour = 50;
	static const int kDigLaneMargin = 3;
	static const int kDigFlightDepth = 3;

	int cx, cy, fz, tx, ty, tz;
	float ox, oy, dx, dy, dl;
	int climb, spade_z = -1, flight = 0;
	int fx, fy, along_x, lx, ly;
	int took = 0;
	const double now = td_world_time;

	if(!td_horde_running() || !td_horde_dig_enabled() || p->body.airborne)
		return 0;
	cx = (int)floorf(p->body.pos.x);
	cy = (int)floorf(p->body.pos.y);
	fz = (int)floorf(p->body.pos.z + 2.25F);

	/* the three licences: the stuck head past its windup, the miller
	   the watch has caught, the detour the weighing owes */
	{
		const int stuck_licence = p->stuck_at >= 0.0 && !leg_led &&
		                         now - p->stuck_at >= kStuckDigWindup &&
		                         now - p->spade_at >= td_horde_dig_seconds();
		const int watch_licence = p->dig_watch_at >= 0.0 &&
		                          now - p->dig_watch_at >= kDigWatchSeconds &&
		                          now - p->spade_at >= td_horde_dig_seconds();
		const int detour_licence = leg_led && p->stuck_at >= 0.0 &&
		                          p->detour_at >= 0.0 &&
		                          now - p->detour_at >= kDigDetourSeconds &&
		                          now - p->spade_at >= td_horde_dig_seconds();
		const int licensed = stuck_licence || watch_licence || detour_licence;
		const int working = now - p->spade_at < kDigStaySeconds;
		if(leg_led && !licensed && !working)
			return 0;

		tx = cx;
		ty = cy;
		tz = fz;
		if(!td_horde_next_dig_step(cx, cy, fz, &tx, &ty, &tz)) {
			/* the licensed head reads the one column it faces
			   straight off the map: solid at its own foot level,
			   up to the run's own top, chipped from the top */
			int sx = 0, sy = 0;
			if(!licensed && !working)
				return 0;
			ox = fabsf(p->body.ori.x);
			oy = fabsf(p->body.ori.y);
			if(ox > oy)
				sx = p->body.ori.x > 0.0F ? 1 : -1;
			else if(oy > 1e-3F)
				sy = p->body.ori.y > 0.0F ? 1 : -1;
			else
				return 0; /* facing nowhere in particular */
			tx = cx + sx;
			ty = cy + sy;
			{
				/* a face may hang as well as stand: a lip riding
				   over a passage corners the walker the same */
				const int hanging = !td_horde_solid(tx, ty, fz - 1) &&
				                    td_horde_solid(tx, ty, fz - 2);
				int z0;
				if(!hanging && !td_horde_solid(tx, ty, fz - 1))
					return 0; /* nothing to stand against at the feet */
				z0 = hanging ? fz - 2 : fz - 1;
				while(z0 > 0 && td_horde_solid(tx, ty, z0 - 1))
					--z0;
				tz = z0;
			}
		}
	}

	dx = (float)tx + 0.5F - p->body.pos.x;
	dy = (float)ty + 0.5F - p->body.pos.y;
	dl = sqrtf(dx * dx + dy * dy);
	if(dl > 1e-3F) {
		p->body.ori.x = dx / dl;
		p->body.ori.y = dy / dl;
		p->body.ori.z = 0.0F;
	}

	/* the crossing against the jump: a climb the legs cannot make is
	   the column to come down, from its own top */
	climb = tz < fz ? fz - tz : 0;
	if(climb > TD_H_WALK_CLIMB) {
		/* THE FRONTAL OATH: of the four neighbours, the face is the
		   one solid at the standing head whose run stands the
		   tallest, and the stair is cut entrance-first INTO it */
		int wx = cx, wy = cy, wz = -1, best = -1;
		static const int kFx[4] = {1, -1, 0, 0};
		static const int kFy[4] = {0, 0, 1, -1};
		for(int n = 0; n < 4; ++n) {
			const int nx = cx + kFx[n], ny = cy + kFy[n];
			const int hanging = !td_horde_solid(nx, ny, fz - 1) &&
			                    td_horde_solid(nx, ny, fz - 2);
			int z0, c0;
			if(!hanging && !td_horde_solid(nx, ny, fz - 1))
				continue;
			z0 = hanging ? fz - 2 : fz - 1;
			while(z0 > 0 && td_horde_solid(nx, ny, z0 - 1))
				--z0;
			c0 = fz - z0;
			if(c0 > best) {
				best = c0;
				wx = nx;
				wy = ny;
				wz = z0;
			}
		}
		if(best > 0) {
			tx = wx;
			ty = wy;
			tz = wz;
			spade_z = wz;
		} else {
			spade_z = tz;
		}
		flight = 1;
	} else if(tz > fz) {
		for(int z = fz; z < tz; ++z) {
			if(td_horde_solid(tx, ty, z)) {
				spade_z = z;
				break;
			}
		}
	}

	/* the lane the stroke cuts runs three wide, on the axis the walk
	   does not step along */
	fx = tx - cx;
	fy = ty - cy;
	along_x = fx * fx >= fy * fy;
	lx = along_x ? 0 : 1;
	ly = along_x ? 1 : 0;

	if(spade_z >= 0) {
		p->input.mf = 0; /* it works standing, not pressed at its wall */
		/* the heel never swings: the breach it waits for is its
		   head's work, not a follower's */
		if(p->ahead_id >= 0 && p->stuck_at < 0.0)
			return 1;
		if(now < p->spade_at + td_horde_dig_seconds())
			return 1;
		if(!td_horde_solid(tx, ty, spade_z))
			return 1; /* the field has not caught up yet */
		if(td_core_column_cell(tx, ty, spade_z))
			return 1;
		if(td_core_zone_cell(tx, ty, spade_z))
			return 1; /* the marker's ground holds the marker's word */
		if(flight) {
			/* the staircase cut whole flights at a stroke: the
			   strips run into the face a block a strip, each
			   strip's room a step higher, the tread never touched,
			   THE ROOM STANDS kStandHead AND HOPS TWO MORE */
			for(int i = 0; i < kDigFlightDepth; ++i) {
				const int sx = tx + fx * i;
				const int sy = ty + fy * i;
				for(int j = -1 - kDigLaneMargin; j <= 1 + kDigLaneMargin; ++j) {
					const int bx = sx + lx * j;
					const int by = sy + ly * j;
					for(int k = 0; k < TD_H_STAND_HEAD + 2; ++k) {
						const int bz = fz - i - k;
						if(bz < 0)
							continue;
						if(!td_horde_solid(bx, by, bz))
							continue;
						if(td_core_column_cell(bx, by, bz))
							continue;
						if(td_core_zone_cell(bx, by, bz))
							continue;
						td_spade_cell(p, bx, by, bz);
						took = 1;
					}
				}
			}
		} else {
			for(int i = -1; i <= 1; ++i) {
				const int bx = tx + lx * i;
				const int by = ty + ly * i;
				if(i != 0 && !td_horde_solid(bx, by, spade_z))
					continue; /* a mate rides along only onto rock */
				if(td_core_column_cell(bx, by, spade_z))
					continue;
				if(td_core_zone_cell(bx, by, spade_z))
					continue;
				td_spade_cell(p, bx, by, spade_z);
				took = 1;
			}
		}
		if(took) {
			p->spade_at = now;
			td_show_swing(p, td_horde_dig_seconds());
			return 1;
		}
		return 0; /* a stroke that moved nothing is no work */
	}
