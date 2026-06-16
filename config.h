#ifndef CONFIG_H
#define CONFIG_H

#include <linux/input-event-codes.h>
#include <stdbool.h>
#include <stdint.h>

#define SV(lit) (String_View){ sizeof(lit)-1, lit }

typedef struct {
        uint16_t input_code;
        float    value;
} Input_Map;

typedef struct {
        Input_Map *items;
        size_t    count;
        size_t    capacity;
} Mappings;

typedef struct {
        uint16_t output_code;
        Mappings mappings;
} Binding;

typedef struct {
        Binding *items;
        size_t  count;
        size_t  capacity;
} Bindings;

typedef struct {
        String_View    name;

        // this will be cleared at the end
        String_Builder sb;

        uint16_t vendor;
        uint16_t product;
        uint16_t version;

        Bindings bindings;
} Config;

bool config_load(Config *cfg, const char *path);
void config_free(Config *cfg);

uint16_t config_code_get(String_View name);
bool config_code_exists(String_View name);

#endif /* CONFIG_H */

#ifdef CONFIG_IMPLEMENTATION

#include <string.h>

#define CONFIG_CODE_MAP_CAP 2048
#define CONFIG_INVALID_CODE UINT16_MAX

typedef struct {
        String_View key;
        uint16_t    value;
} Config_Code_Entry;

typedef struct {
        String_View key;
        uint16_t    value;
        bool        occupied;
} Config_Code_Slot;

/*
 * event_codes.x should contain:
 *
 *      X(KEY_A)
 *      X(KEY_B)
 *      X(KEY_C)
 *      X(BTN_SOUTH)
 *      X(ABS_X)
 *      ...
 */
static Config_Code_Entry config_code_entries[] = {
#define X(name) {{sizeof(#name) - 1, #name}, name},
#include "event_codes.x"
#undef X
};


static Config_Code_Slot config_code_map[CONFIG_CODE_MAP_CAP];

static bool config_code_map_initialized;

// from somewhere
static uint64_t config_hash_sv(String_View sv) {
        uint64_t hash = 14695981039346656037ull;

        for (size_t i = 0; i < sv.count; ++i) {
                hash ^= (uint8_t)sv.data[i];
                hash *= 1099511628211ull;
        }

        return hash;
}

static void config_code_map_init(void) {
        if (config_code_map_initialized)
                return;

        for (size_t i = 0; i < ARRAY_LEN(config_code_entries); ++i) {
                uint64_t hash = config_hash_sv(config_code_entries[i].key);

                size_t idx = hash & (CONFIG_CODE_MAP_CAP - 1);

                while (config_code_map[idx].occupied) {
                        idx = (idx + 1) & (CONFIG_CODE_MAP_CAP - 1);
                }

                config_code_map[idx].occupied = true;
                config_code_map[idx].key = config_code_entries[i].key;
                config_code_map[idx].value = config_code_entries[i].value;
        }

        config_code_map_initialized = true;
}

uint16_t config_code_get(String_View key) {
        config_code_map_init();

        uint64_t hash = config_hash_sv(key);

        size_t idx = hash & (CONFIG_CODE_MAP_CAP - 1);

        while (config_code_map[idx].occupied) {
                if (sv_eq(config_code_map[idx].key, key)) {
                        return config_code_map[idx].value;
                }

                idx = (idx + 1) & (CONFIG_CODE_MAP_CAP - 1);
        }

        return CONFIG_INVALID_CODE;
}

bool config_code_exists(String_View key) {
        return config_code_get(key) != CONFIG_INVALID_CODE;
}

void config_free(Config *cfg) {
        if (!cfg)
                return;

        for (size_t i = 0; i < cfg->bindings.count; ++i) {
                free(cfg->bindings.items[i].mappings.items);
        }

        free(cfg->bindings.items);
        sb_free(cfg->sb);

        memset(cfg, 0, sizeof(*cfg));
}

bool config_load(Config *cfg, const char *path) {
        memset(cfg, 0, sizeof(*cfg));

        if (!read_entire_file(path, &cfg->sb)) {
                fprintf(stderr, "failed to read %s\n", path);
                return false;
        }

        String_View content = sb_to_sv(cfg->sb);

        while (content.count > 0) {
                String_View line = sv_chop_by_delim(&content, '\n');

                line = sv_trim(line);

                if (line.count == 0)
                        continue;

                if (line.data[0] == '#')
                        continue;

                String_View lhs = sv_chop_by_delim(&line, '=');
                String_View rhs = line;

                lhs = sv_trim(lhs);
                rhs = sv_trim(rhs);

                if (sv_eq(lhs, SV("NAME"))) {
                        cfg->name = rhs;
                        continue;
                }

                if (sv_eq(lhs, SV("VENDOR"))) {
                        cfg->vendor = (uint16_t)strtoul(nob_temp_sv_to_cstr(rhs), NULL, 0);
                        continue;
                }

                if (sv_eq(lhs, SV("PRODUCT"))) {
                        cfg->product = (uint16_t)strtoul(nob_temp_sv_to_cstr(rhs), NULL, 0);
                        continue;
                }

                if (sv_eq(lhs, SV("VERSION"))) {
                        cfg->version = (uint16_t)strtoul(nob_temp_sv_to_cstr(rhs), NULL, 0);
                        continue;
                }

                uint16_t output_code = config_code_get(lhs);

                if (output_code == CONFIG_INVALID_CODE) {
                        fprintf(stderr, "unknown output '%.*s'\n", SV_Arg(lhs));
                        continue;
                }

                Binding binding = {0};
                binding.output_code = output_code;

                while (rhs.count > 0) {
                        String_View token = sv_chop_by_delim(&rhs, ',');

                        token = sv_trim(token);

                        if (token.count == 0)
                                continue;

                        String_View input_name = sv_chop_by_delim(&token, ':');

                        input_name = sv_trim(input_name);

                        float value = 1.0f;

                        if (token.count > 0) {
                                value = strtof(nob_temp_sv_to_cstr(token), NULL);
                        }

                        uint16_t input_code = config_code_get(input_name);

                        if (input_code == CONFIG_INVALID_CODE) {
                                fprintf(stderr, "unknown input '%.*s'\n", SV_Arg(input_name));
                                continue;
                        }

                        Input_Map map = {
                                .input_code = input_code,
                                .value = value,
                        };

                        da_append(&binding.mappings, map);
                }

                da_append(&cfg->bindings, binding);
        }

        return true;
}

#endif /* CONFIG_IMPLEMENTATION */
