/*
 * Copyright (c) 2026, jwaxy <jwaxy.is-a.dev>
 * Copyright (c) 2026, Anya Rihtarshich <vesui@proton.me>
 * Copyright (c) 2026, Pixel Brush <pixelbrush.dev>
 *
 * SPDX-License-Identifier: AGPL-3.0-only
 *
*/

// This is a pure C API. No C++ allowed!
// For easy binding purposes.

#ifndef ADDON_API_H
#define ADDON_API_H

#include <stdbool.h>
#include <stdint.h>

#define ADDON_API_VERSION 7
#define ADDON_API_VERSION 7

typedef struct bp_api bp_api;
typedef struct bp_player bp_player;
typedef struct bp_inventory bp_inventory;
typedef struct bp_entity bp_entity;
typedef struct bp_world bp_world;
typedef struct bp_cmd_node bp_cmd_node;
typedef struct bp_cmd_action_ctx bp_cmd_action_ctx;

typedef struct {
	double x;
	double y;
	double z;
} bp_vec3;

typedef struct {
	int32_t x;
	int32_t y; // Also used for z
} bp_vec2i;

#define BP_ITEM_NONE ((int16_t)-1)

typedef struct {
	int16_t id;
	int8_t count;
	int16_t data;
} bp_item_stack;

typedef struct {
	int32_t x;
	int32_t y;
	int32_t z;
} bp_block_pos;

typedef struct {
	int8_t id;
	uint8_t meta;
} bp_block;

#define BP_CHUNK_WIDTH 16
#define BP_CHUNK_HEIGHT 128
#define BP_CHUNK_AREA (BP_CHUNK_WIDTH * BP_CHUNK_WIDTH)
#define BP_CHUNK_VOLUME (BP_CHUNK_WIDTH * BP_CHUNK_WIDTH * BP_CHUNK_HEIGHT)

// This is mostly dictates which sprite the client should use for the inventory
typedef uint8_t bp_inventory_type;
enum {
	BP_INV_PLAYER,
	BP_INV_CHEST,
	BP_INV_LARGE_CHEST,
	BP_INV_CRAFTING_TABLE,
	BP_INV_DISPENSER,
	BP_INV_FURNACE,
};

typedef uint8_t bp_click_type;
enum {
	BP_CLICK_LEFT,
	BP_CLICK_RIGHT,
	BP_CLICK_SHIFT_LEFT,
	BP_CLICK_SHIFT_RIGHT,
	BP_CLICK_OUTSIDE_LEFT, // slot = -999
	BP_CLICK_OUTSIDE_RIGHT, // slot = -999
};

typedef uint8_t bp_damage_type;
enum {
	BP_DAMAGE_NONE,
	BP_DAMAGE_FALL,
	BP_DAMAGE_DROWN,
	BP_DAMAGE_BURN,
	BP_DAMAGE_LAVA,
	BP_DAMAGE_PUNCH,
	BP_DAMAGE_ARROW,
	BP_DAMAGE_EXPLOSION,
	BP_DAMAGE_LIGHTNING,
	BP_DAMAGE_SUFFOCATION,
	BP_DAMAGE_COMMAND,
	BP_DAMAGE_VOID,
	BP_DAMAGE_CACTUS,
	BP_DAMAGE_ITEM
};

typedef uint8_t bp_cmd_node_type;
enum {
	BP_CMD_LITERAL,
	BP_CMD_STRING,
	BP_CMD_GREEDY_STRING,
	BP_CMD_INTEGER,
	BP_CMD_FLOAT,
	BP_CMD_BOOLEAN,
	BP_CMD_ENUM,
	BP_CMD_VEC3,
};

typedef uint8_t bp_axis;
enum {
	BP_AXIS_X,
	BP_AXIS_Y,
	BP_AXIS_Z,
};

typedef struct {
	float x;
	float y;
	float z;
	uint8_t relativeAxes; // bitmask
} bp_cmd_vec3;

typedef void (*bp_cmd_action_fn)(const bp_api* api, const bp_cmd_action_ctx* ctx, void* userData);

struct bp_api {
	uint32_t version;
	void* internal; // Don't touch this.

	struct {
		void (*info)(const bp_api* api, const char* message);
		void (*warning)(const bp_api* api, const char* message);
		void (*error)(const bp_api* api, const char* message);
	} log;

	struct {
		int (*getPlayerCount)(const bp_api* api);
		bp_player* (*getPlayerAt)(const bp_api* api, int index); // Used with getPlayerCount
		void (*stop)(const bp_api* api, float timeout);
		double (*getMsptAverage)(const bp_api* api);
		double (*getTpsAverage)(const bp_api* api);
		const char* (*getVersion)();
	} server;

	struct {
		void (*sendMessage)(bp_player* player, const char* message);
		void (*kick)(const bp_api* api, bp_player* player, const char* reason);
		const char* (*getUsername)(bp_player* player);
		bp_entity* (*getEntity)(bp_player* player);
		// Returns the player's own inventory
		bp_inventory* (*getInventory)(bp_player* player); // Can return NULL
		bp_inventory* (*getOpenInventory)(bp_player* player);
		// Returns true if the requested inventory has opened
		bool (*openInventory)(const bp_api* api, bp_player* player, bp_inventory* inventory);
		void (*closeInventory)(const bp_api* api, bp_player* player);
		int (*getHeldSlot)(bp_player* player); // Selected hotbar slot, 0-8
	} player;

	struct {
		bp_item_stack (*getItem)(bp_inventory* inventory, int slot);
		void (*setItem)(bp_inventory* inventory, int slot, bp_item_stack item);
		int (*getSize)(bp_inventory* inventory);
		// Note: setSize doesn't exist because resizing would break slot ordering

		// Helper that handles all possible cases like merging, overflow, stacking
		// Returns left-over count
		int (*addItem)(bp_inventory* inventory, bp_item_stack item);

		bp_inventory_type (*getType)(bp_inventory* inventory);
		// True if the inventory is a container
		bool (*getContainerPos)(bp_inventory* inventory, bp_world** outWorld, bp_block_pos* outPos);
		// Note: For large chests you need to call this for both halves
		bp_inventory* (*getAtBlock)(bp_world* world, bp_block_pos pos);

		const char* (*getName)(bp_inventory* inventory);
		// Note: Vanilla can't change an already open inventory's name
		void (*setName)(bp_inventory* inventory, const char* name);

		// Hint: If you are going to create custom UIs and want to prevent items from being modified:
		// Use: `if (api->player.getOpenInventory(ev->player) == shopInv) ev->cancel = true;`
		// Checking only `ev->inventory == shopInv` is not enough,
		// shift-click events are called on the player's inventory.
		bp_inventory* (*create)(const bp_api* api, const char* name, int size, bp_inventory_type type);
		// You can only destroy inventories that you created using create()
		void (*destroy)(const bp_api* api, bp_inventory* inventory);
	} inventory;

	struct {
		bp_vec3 (*getPosition)(bp_entity* entity);
		void (*setPosition)(bp_entity* entity, bp_vec3 position);
		bp_world* (*getWorld)(bp_entity* entity);
		bp_player* (*toPlayer)(bp_entity* entity); // Only works if the entity is a player, of course, NULL otherwise
	} entity;

	struct {
		void (*setBlock)(bp_world* world, bp_block_pos pos, bp_block block);
		bp_block (*getBlock)(bp_world* world, bp_block_pos pos);
		void (*sendBlockUpdate)(bp_world* world, bp_block_pos pos, bp_block block);
		// Chunk functions
		bool (*isChunkLoaded)(bp_world* world, bp_vec2i pos); // If the Chunk is currently loaded
		bool (*isChunkFinished)(bp_world* world, bp_vec2i pos); // If Chunk is currently loaded and fully populated
		// Get chunk data
		bool (*getChunkBlockArray)(bp_world* world, bp_vec2i pos, int8_t* out); // out = BP_CHUNK_VOLUME (32768 Bytes)
		bool (*getChunkMetaArray)(bp_world* world, bp_vec2i pos, uint8_t* out); // out = BP_CHUNK_VOLUME (32768 Bytes)
		bool (*getChunkBlockMetaArray)(bp_world* world, bp_vec2i pos, bp_block* out); // out = BP_CHUNK_VOLUME x sizeof(bp_block)
		bool (*getChunkBlockLightArray)(bp_world* world, bp_vec2i pos, uint8_t* out); // out = BP_CHUNK_VOLUME (32768 Bytes)
		bool (*getChunkSkyLightArray)(bp_world* world, bp_vec2i pos, uint8_t* out); // out = BP_CHUNK_VOLUME (32768 Bytes)
		// Highest of the sky light and block light, without the day/night sky light reduction
		bool (*getChunkLightArray)(bp_world* world, bp_vec2i pos, uint8_t* out); // out = BP_CHUNK_VOLUME (32768 Bytes)
		// Height of the highest light-blocking block + 1 per column, index is bp_chunk_column_index()
		bool (*getChunkHeightmap)(bp_world* world, bp_vec2i pos, uint8_t* out); // out = BP_CHUNK_AREA (256 Bytes)
	} world;

	struct {
		bp_cmd_node* (*makeNode)(const char* name, bp_cmd_node_type type);
		bp_cmd_node* (*makeIntegerEx)(const char* name, int min, int max);
		bp_cmd_node* (*makeFloatEx)(const char* name, float min, float max);
		bp_cmd_node* (*makeEnum)(const char* name, const char* values[]); // Null-terminated array
		void (*addChild)(bp_cmd_node* parent, bp_cmd_node* child);
		void (*sendActionFeedback)(const bp_cmd_action_ctx* ctx, const char* message);
		bp_entity* (*getActionExecutor)(const bp_cmd_action_ctx* ctx); // Might return NULL (e.g. console runs)
		bool (*getStringArg)(const bp_cmd_action_ctx* ctx, const char* name, const char** out);
		bool (*getIntegerArg)(const bp_cmd_action_ctx* ctx, const char* name, int* out);
		bool (*getFloatArg)(const bp_cmd_action_ctx* ctx, const char* name, float* out);
		bool (*getBooleanArg)(const bp_cmd_action_ctx* ctx, const char* name, bool* out);
		// Output is an index in the original enum values array
		bool (*getEnumArg)(const bp_cmd_action_ctx* ctx, const char* name, int* out);
		bool (*getVec3Arg)(const bp_cmd_action_ctx* ctx, const char* name, bp_cmd_vec3* out);
		void (*setAction)(const bp_api* api, bp_cmd_node* node, bp_cmd_action_fn action, void* userData);
		// Text shown for this command in /help
		void (*setDescription)(bp_cmd_node* node, const char* description);
		// Only operators may run this node
		void (*requireOperator)(bp_cmd_node* node);
		// Note: This consumes the root node and it's children, don't hold references to them
		void (*registerCommand)(const bp_api* api, bp_cmd_node* root);
		// Note: All addon commands are automatically unregistered on unloads/disablements
		// Returns true if any commands were un-registered
		bool (*unregisterCommand)(const bp_api* api, const char* name);
		bool (*execute)(const bp_api* api, bp_player* sender, const char* cmdline);
	} cmd;
};

typedef struct {
	bp_player* player;
} bp_player_join_event;

typedef struct {
	bp_player* player;
} bp_player_leave_event;

typedef struct {
	bp_player* player;
	const char* message;

	// --- Modifiable fields ---
	bool cancel;
} bp_player_chat_event;

typedef struct {
	bp_player* player;

	// --- Modifiable fields ---
	bp_vec3 from;
	bp_vec3 to;
	bool cancel;
} bp_player_move_event;

typedef struct {
	bp_player* player;

	// --- Modifiable fields ---
	bp_inventory* inventory;
	bool cancel;
} bp_inventory_open_event;

typedef struct {
	bp_player* player;
	bp_inventory* inventory;
	bool fromClient;
} bp_inventory_close_event;

typedef struct {
	bp_player* player;
	bp_inventory* inventory;
	int slot;
	bp_click_type click;
	bp_item_stack clickedItem;
	bp_item_stack cursorItem;

	// --- Modifiable fields ---
	bool cancel;
} bp_inventory_pre_click_event;

typedef struct {
	bp_player* player;
	bp_inventory* inventory;
	int slot;
	bp_click_type click;
	bp_item_stack slotBefore;
	bp_item_stack slotAfter;
	bp_item_stack cursorBefore;
	bp_item_stack cursorAfter;
} bp_inventory_click_event;

// Note: This isn't called right when a change happens,
// instead is called each tick for every change that happened inside the tick
typedef struct {
	bp_inventory* inventory;
	int slot;
	bp_item_stack previous;
	bp_item_stack current;
} bp_inventory_change_event;

typedef struct {
	bp_player* player;

	// --- Modifiable fields ---
	bp_item_stack item;
	bool cancel;
} bp_item_use_event;

typedef struct {
	bp_player* player;
	bp_world* world;

	// --- Modifiable fields ---
	bp_item_stack heldItem;
	bp_block_pos blockPos;
	bp_block block;
	bool cancel;
} bp_block_use_event;

typedef struct {
	bp_player* player;
	bp_world* world;

	// --- Modifiable fields ---
	bp_item_stack tool;
	bp_block_pos blockPos;
	bp_block block;
	bool cancel;
} bp_block_break_event;

typedef struct {
	bp_player* player;
	bp_world* world;

	// --- Modifiable fields ---
	bp_block_pos blockPos;
	int8_t blockId;
	bool cancel;
} bp_block_place_event;

typedef struct {
	bp_world* world;
	bp_vec2i chunkPos;
} bp_world_chunk_finished_event;

typedef struct {
	bp_world* world;
	bp_vec2i chunkPos;
} bp_world_chunk_unloaded_event;

typedef struct {
	bp_entity* entity;
	bp_entity* attacker; // Can be NULL

	// --- Modifiable fields ---
	int amount;
	bp_damage_type type;
	bool cancel;
} bp_entity_damage_event;

typedef struct {
} bp_server_tick_event;

typedef struct {
	const char* crash_log;
	const char* crash_log_path;
	const char* version_string;
} bp_crash_event;

typedef void (*bp_player_join_fn)(const bp_api* api, const bp_player_join_event* event);
typedef void (*bp_player_leave_fn)(const bp_api* api, const bp_player_leave_event* event);
typedef void (*bp_player_chat_fn)(const bp_api* api, bp_player_chat_event* event);
typedef void (*bp_player_move_fn)(const bp_api* api, bp_player_move_event* event);
typedef void (*bp_inventory_open_fn)(const bp_api* api, bp_inventory_open_event* event);
typedef void (*bp_inventory_close_fn)(const bp_api* api, const bp_inventory_close_event* event);
typedef void (*bp_inventory_pre_click_fn)(const bp_api* api, bp_inventory_pre_click_event* event);
typedef void (*bp_inventory_click_fn)(const bp_api* api, const bp_inventory_click_event* event);
typedef void (*bp_inventory_change_fn)(const bp_api* api, const bp_inventory_change_event* event);
typedef void (*bp_item_use_fn)(const bp_api* api, bp_item_use_event* event);
typedef void (*bp_block_use_fn)(const bp_api* api, bp_block_use_event* event);
typedef void (*bp_block_break_fn)(const bp_api* api, bp_block_break_event* event);
typedef void (*bp_block_place_fn)(const bp_api* api, bp_block_place_event* event);
typedef void (*bp_world_chunk_finished_fn)(const bp_api* api, bp_world_chunk_finished_event* event);
typedef void (*bp_world_chunk_unloaded_fn)(const bp_api* api, bp_world_chunk_unloaded_event* event);
typedef void (*bp_entity_damage_fn)(const bp_api* api, bp_entity_damage_event* event);
typedef void (*bp_server_tick_fn)(const bp_api* api, const bp_server_tick_event* event);
typedef void (*bp_crash_event_fn)(const bp_api* api, const bp_crash_event* event);
typedef void (*bp_addon_load_fn)(const bp_api* api);
typedef void (*bp_addon_unload_fn)(const bp_api* api);

typedef struct {
	bp_player_join_fn playerJoin;
	bp_player_leave_fn playerLeave;
	bp_player_chat_fn playerChat;
	bp_player_move_fn playerMove;
	bp_item_use_fn itemUse;
	bp_inventory_open_fn inventoryOpen;
	bp_inventory_close_fn inventoryClose;
	bp_inventory_pre_click_fn inventoryPreClick;
	bp_inventory_click_fn inventoryClick;
	bp_inventory_change_fn inventoryChange;
	bp_block_break_fn blockBreak;
	bp_block_place_fn blockPlace;
	bp_block_use_fn blockUse;
	bp_world_chunk_finished_fn worldChunkFinished;
	bp_world_chunk_unloaded_fn worldChunkUnloaded;
	bp_entity_damage_fn entityDamage;
	bp_server_tick_fn serverTick;
	bp_crash_event_fn crash;
	bp_addon_load_fn addonLoad;
	bp_addon_unload_fn addonUnload;
} bp_addon_events;

typedef struct {
	const char* id;
	const char* name;
	const char* version;
	// API version 0 = uninitialized/ignore/any
	uint32_t min_api_version;
	uint32_t max_api_version;

	bp_addon_events events;
} bp_addon_info;

/* Export this as "bp_addon" from your addon.
 * Note that you should never call any api functions in here!
 * Just return your addon's info, nothing else
 */
typedef bp_addon_info (*bp_addon_fn)(const bp_api* api);

// Standalone functions
bool bp_block_pos_equals(bp_block_pos a, bp_block_pos b);

int bp_chunk_index(int x, int y, int z);
int bp_chunk_column_index(int x, int z);

bool bp_cmd_vec3_is_relative(bp_cmd_vec3 vec, bp_axis axis);
void bp_cmd_vec3_set_relative(bp_cmd_vec3* vec, bp_axis axis, bool relative);

#ifdef ADDON_API_IMPLEMENTATION
bool bp_block_pos_equals(bp_block_pos a, bp_block_pos b) {
	return a.x == b.x && a.y == b.y && a.z == b.z;
}

int bp_chunk_index(int x, int y, int z) {
	return y + (z * BP_CHUNK_HEIGHT) + (x * BP_CHUNK_HEIGHT * BP_CHUNK_WIDTH);
}

int bp_chunk_column_index(int x, int z) {
	return (z * BP_CHUNK_WIDTH) + x;
}

bool bp_cmd_vec3_is_relative(bp_cmd_vec3 vec, bp_axis axis) {
	return (vec.relativeAxes & (1u << axis)) != 0;
}

void bp_cmd_vec3_set_relative(bp_cmd_vec3* vec, bp_axis axis, bool relative) {
	if (relative)
		vec->relativeAxes |= (1u << axis);
	else
		vec->relativeAxes &= ~(1u << axis);
}
#endif

#endif