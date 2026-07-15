
#include "typio/typio.h"

#include <assert.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#ifndef TYPIO_TEST_RIME_ENGINE_PATH
#error "TYPIO_TEST_RIME_ENGINE_PATH must be defined"
#endif

#ifndef TYPIO_TEST_BASIC_ENGINE_PATH
#error "TYPIO_TEST_BASIC_ENGINE_PATH must be defined"
#endif

static const TypioEngineInfo basic_engine_info = {
    .name = "basic",
    .display_name = "Basic",
    .description = "Process-backed basic test engine.",
    .author = "test",
    .icon = "input-keyboard",
    .language = "en",
    .type = TYPIO_ENGINE_TYPE_KEYBOARD,
};

static const char *const rime_required_caps[] = {
    "preedit", "candidates", NULL,
};

static const char *const rime_optional_caps[] = {
    "prediction", "learning", NULL,
};

static const TypioEngineInfo rime_engine_info = {
    .name = "rime",
    .display_name = "Rime",
    .description = "Chinese input engine powered by librime.",
    .author = "Typio",
    .icon = "typio-rime-symbolic",
    .language = "zh",
    .type = TYPIO_ENGINE_TYPE_KEYBOARD,
    .required_capabilities = rime_required_caps,
    .optional_capabilities = rime_optional_caps,
};

static int register_test_engines(TypioInstance *instance,
                                 const TypioInstanceConfig *config) {
    TypioRegistry *registry = typio_instance_get_registry(instance);
    if (!registry) {
        return 0;
    }
    int count = 0;
    const char *const basic_argv[] = {TYPIO_TEST_BASIC_ENGINE_PATH, NULL};
    const char *const rime_argv[] = {
        TYPIO_TEST_RIME_ENGINE_PATH,
        "--config-dir",
        config && config->config_dir ? config->config_dir : "",
        "--data-dir",
        config && config->data_dir ? config->data_dir : "",
        "--state-dir",
        config && config->state_dir ? config->state_dir : "",
        NULL,
    };

    if (typio_registry_register_engine_process(
            registry, &basic_engine_info, basic_argv) == TYPIO_OK) {
        count++;
    }

    if (typio_registry_register_engine_process(
            registry, &rime_engine_info, rime_argv) == TYPIO_OK) {
        count++;
    }
    return count;
}

static int tests_run = 0;
static int tests_passed = 0;

#define TEST(name) \
    static void test_##name(void); \
    static void run_test_##name(void) { \
        printf("  Running %s... ", #name); \
        tests_run++; \
        test_##name(); \
        tests_passed++; \
        printf("OK\n"); \
    } \
    static void test_##name(void)

#define ASSERT(expr) \
    do { \
        if (!(expr)) { \
            printf("FAILED\n"); \
            printf("    Assertion failed: %s\n", #expr); \
            printf("    At %s:%d\n", __FILE__, __LINE__); \
            exit(1); \
        } \
    } while (0)

#define ASSERT_EQ(a, b) ASSERT((a) == (b))
#define ASSERT_NOT_NULL(a) ASSERT((a) != nullptr)
#define ASSERT_STR_EQ(a, b) ASSERT(strcmp((a), (b)) == 0)
#define ASSERT_STATUS_ICON(capture, expected) \
    do { \
        if (!(capture).status_icon || strcmp((capture).status_icon, (expected)) != 0) { \
            printf("FAILED\n"); \
            printf("    Expected status icon: %s\n", (expected)); \
            printf("    Actual status icon: %s\n", \
                   (capture).status_icon ? (capture).status_icon : "(null)"); \
            printf("    At %s:%d\n", __FILE__, __LINE__); \
            exit(1); \
        } \
    } while (0)
#define ASSERT_ACTIVE_KEYBOARD_READY(registry) \
    do { \
        TypioEngineAvailability availability = \
            typio_registry_get_active_keyboard_availability((registry)); \
        if (availability != TYPIO_ENGINE_READY) { \
            printf("FAILED\n"); \
            printf("    Active keyboard availability: %d\n", (int)availability); \
            printf("    At %s:%d\n", __FILE__, __LINE__); \
            exit(1); \
        } \
    } while (0)

typedef struct CaptureState {
    char *commit_text;
    char *preedit_text;
    size_t composition_callback_count;
    size_t candidate_count;
    int candidate_selected;
    uint32_t host_managed_selection;
    uint64_t candidate_signature;
    char *status_icon;
} CaptureState;

static void free_capture(CaptureState *capture) {
    if (!capture) {
        return;
    }
    free(capture->commit_text);
    free(capture->preedit_text);
    free(capture->status_icon);
    memset(capture, 0, sizeof(*capture));
}

static bool ensure_dir(const char *path) {
    return mkdir(path, 0755) == 0 || errno == EEXIST;
}

static bool write_file(const char *path, const char *content) {
    FILE *file = fopen(path, "w");
    if (!file) {
        return false;
    }
    fputs(content, file);
    fclose(file);
    return true;
}

static void capture_commit([[maybe_unused]] TypioInputContext *ctx, const char *text, void *user_data) {
    CaptureState *capture = user_data;

    free(capture->commit_text);
    capture->commit_text = text ? strdup(text) : nullptr;
}

static void capture_composition([[maybe_unused]] TypioInputContext *ctx,
                                 const TypioComposition *composition,
                                 void *user_data) {
    CaptureState *capture = user_data;
    size_t total = 0;
    char *buffer;

    free(capture->preedit_text);
    capture->preedit_text = nullptr;
    capture->composition_callback_count++;

    if (composition && composition->segment_count > 0) {
        for (size_t i = 0; i < composition->segment_count; ++i) {
            total += strlen(composition->segments[i].text);
        }

        buffer = calloc(total + 1, 1);
        ASSERT_NOT_NULL(buffer);

        for (size_t i = 0; i < composition->segment_count; ++i) {
            strcat(buffer, composition->segments[i].text);
        }

        capture->preedit_text = buffer;
    }

    capture->candidate_count = composition ? composition->candidate_count : 0;
    capture->candidate_selected = composition ? composition->selected : -1;
    capture->host_managed_selection =
        composition ? composition->host_managed_selection : TYPIO_HOST_SEL_NONE;
    capture->candidate_signature = composition ? composition->content_signature : 0;
}

static void capture_status_icon([[maybe_unused]] TypioInstance *instance,
                                const char *icon_name,
                                void *user_data) {
    CaptureState *capture = user_data;

    free(capture->status_icon);
    capture->status_icon = icon_name ? strdup(icon_name) : nullptr;
}

static TypioKeyEvent *key_event_for_char(char ch) {
    return typio_key_event_new(TYPIO_EVENT_KEY_PRESS,
                               (uint32_t)ch,
                               (uint32_t)ch,
                               TYPIO_MOD_NONE);
}

static TypioKeyEvent *keysym_press_event(uint32_t keycode, uint32_t keysym) {
    return typio_key_event_new(TYPIO_EVENT_KEY_PRESS, keycode, keysym, TYPIO_MOD_NONE);
}

static TypioKeyEvent *bare_shift_event(TypioEventType type) {
    return typio_key_event_new(type, 50, TYPIO_KEY_Shift_L, TYPIO_MOD_NONE);
}

static TypioKeyEvent *shifted_symbol_event(uint32_t keycode, uint32_t keysym,
                                             uint32_t base_keysym) {
    TypioKeyEvent *ev = typio_key_event_new(TYPIO_EVENT_KEY_PRESS, keycode,
                                              keysym, TYPIO_MOD_SHIFT);
    if (ev) {
        ev->base_keysym = base_keysym;
    }
    return ev;
}

static void reset_update_counters(CaptureState *capture) {
    if (!capture) {
        return;
    }

    capture->composition_callback_count = 0;
}

static bool ensure_rime_user_data(const char *data_dir) {
    char rime_dir[1024];
    char path[1024];
    if (snprintf(rime_dir, sizeof(rime_dir), "%s/rime", data_dir) >= (int)sizeof(rime_dir))
        return false;
    if (!ensure_dir(rime_dir))
        return false;

    if (snprintf(path, sizeof(path), "%s/default.custom.yaml", rime_dir) >= (int)sizeof(path))
        return false;
    if (!write_file(path,
                    "patch:\n"
                    "  schema_list:\n"
                    "    - schema: typio_test\n"
                    "  menu/page_size: 5\n"
                    "  key_binder/bindings:\n"
                    "    - {accept: \"Shift+space\", toggle: ascii_mode, when: always}\n"))
        return false;

    if (snprintf(path, sizeof(path), "%s/typio_test.schema.yaml", rime_dir) >= (int)sizeof(path))
        return false;
    if (!write_file(path,
                    "schema:\n"
                    "  schema_id: typio_test\n"
                    "  name: \"Typio Test\"\n"
                    "  version: \"1\"\n"
                    "switches:\n"
                    "  - name: ascii_mode\n"
                    "    reset: 0\n"
                    "    states: [\"中\", \"A\"]\n"
                    "engine:\n"
                    "  processors:\n"
                    "    - ascii_composer\n"
                    "    - recognizer\n"
                    "    - key_binder\n"
                    "    - speller\n"
                    "    - punctuator\n"
                    "    - selector\n"
                    "    - navigator\n"
                    "    - express_editor\n"
                    "  segmentors:\n"
                    "    - ascii_segmentor\n"
                    "    - matcher\n"
                    "    - abc_segmentor\n"
                    "    - punct_segmentor\n"
                    "    - fallback_segmentor\n"
                    "  translators:\n"
                    "    - table_translator\n"
                    "    - punct_translator\n"
                    "speller:\n"
                    "  alphabet: zyxwvutsrqponmlkjihgfedcba\n"
                    "  delimiter: \" '\"\n"
                    "punctuator:\n"
                    "  half_shape:\n"
                    "    \"?\": {commit: \"？\"}\n"
                    "  full_shape:\n"
                    "    \"?\": {commit: \"？\"}\n"
                    "translator:\n"
                    "  dictionary: typio_test\n"
                    "  enable_user_dict: false\n"))
        return false;

    if (snprintf(path, sizeof(path), "%s/typio_test.dict.yaml", rime_dir) >= (int)sizeof(path))
        return false;
    return write_file(path,
                      "---\n"
                      "name: typio_test\n"
                      "version: \"1\"\n"
                      "sort: by_weight\n"
                      "use_preset_vocabulary: false\n"
                      "...\n"
                      "你\tni\t100\n"
                      "呢\tni\t90\n"
                      "泥\tni\t80\n"
                      "尼\tni\t70\n"
                      "拟\tni\t60\n"
                      "逆\tni\t50\n");
}

TEST(load_and_compose) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};

    ASSERT_NOT_NULL(mkdtemp(temp_root));

    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);
    ASSERT_ACTIVE_KEYBOARD_READY(typio_instance_get_registry(instance));

    TypioRegistry *registry = typio_instance_get_registry(instance);
    ASSERT_NOT_NULL(registry);
    char *active_name = typio_registry_get_active_keyboard(registry);
    ASSERT_NOT_NULL(active_name);
    ASSERT_STR_EQ(active_name, "rime");
    typio_free_string(active_name);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);

    typio_input_context_set_commit_callback(ctx, capture_commit, &capture);
    typio_input_context_set_composition_callback(ctx, capture_composition, &capture);
    typio_input_context_focus_in(ctx);

    TypioKeyEvent *n_key = key_event_for_char('n');
    TypioKeyEvent *i_key = key_event_for_char('i');
    TypioKeyEvent *space_key = key_event_for_char(' ');

    ASSERT_NOT_NULL(n_key);
    ASSERT_NOT_NULL(i_key);
    ASSERT_NOT_NULL(space_key);

    ASSERT(typio_input_context_process_key(ctx, n_key));
    ASSERT(typio_input_context_process_key(ctx, i_key));
    ASSERT(capture.candidate_count > 0 || (capture.preedit_text && *capture.preedit_text));

    ASSERT(typio_input_context_process_key(ctx, space_key));
    ASSERT(capture.commit_text && *capture.commit_text);

    typio_key_event_free(n_key);
    typio_key_event_free(i_key);
    typio_key_event_free(space_key);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(switch_to_rime_first_shift_toggles_latin_mode) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *shift_press;
    TypioKeyEvent *shift_release;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"basic\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "basic"), TYPIO_OK);
    typio_instance_set_status_icon_changed_callback(instance, capture_status_icon, &capture);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_focus_in(ctx);

    TypioRegistry *registry = typio_instance_get_registry(instance);
    ASSERT_NOT_NULL(registry);
    ASSERT_EQ(typio_registry_set_active_keyboard(registry, "rime"), TYPIO_OK);

    shift_press = bare_shift_event(TYPIO_EVENT_KEY_PRESS);
    shift_release = bare_shift_event(TYPIO_EVENT_KEY_RELEASE);
    ASSERT_NOT_NULL(shift_press);
    ASSERT_NOT_NULL(shift_release);

    (void)typio_input_context_process_key(ctx, shift_press);
    (void)typio_input_context_process_key(ctx, shift_release);
    ASSERT_STATUS_ICON(capture, "typio-rime-latin-symbolic");

    typio_key_event_free(shift_press);
    typio_key_event_free(shift_release);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(switch_back_to_rime_first_shift_toggles_latin_mode) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *shift_press;
    TypioKeyEvent *shift_release;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);
    typio_instance_set_status_icon_changed_callback(instance, capture_status_icon, &capture);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_focus_in(ctx);

    TypioRegistry *registry = typio_instance_get_registry(instance);
    ASSERT_NOT_NULL(registry);
    ASSERT_EQ(typio_registry_set_active_keyboard(registry, "basic"), TYPIO_OK);
    ASSERT_EQ(typio_registry_set_active_keyboard(registry, "rime"), TYPIO_OK);

    shift_press = bare_shift_event(TYPIO_EVENT_KEY_PRESS);
    shift_release = bare_shift_event(TYPIO_EVENT_KEY_RELEASE);
    ASSERT_NOT_NULL(shift_press);
    ASSERT_NOT_NULL(shift_release);

    (void)typio_input_context_process_key(ctx, shift_press);
    (void)typio_input_context_process_key(ctx, shift_release);
    ASSERT_STATUS_ICON(capture, "typio-rime-latin-symbolic");

    typio_key_event_free(shift_press);
    typio_key_event_free(shift_release);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(refocus_preserves_latin_mode) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *shift_press;
    TypioKeyEvent *shift_release;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);
    typio_instance_set_status_icon_changed_callback(instance, capture_status_icon, &capture);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_focus_in(ctx);

    shift_press = bare_shift_event(TYPIO_EVENT_KEY_PRESS);
    shift_release = bare_shift_event(TYPIO_EVENT_KEY_RELEASE);
    ASSERT_NOT_NULL(shift_press);
    ASSERT_NOT_NULL(shift_release);

    (void)typio_input_context_process_key(ctx, shift_press);
    (void)typio_input_context_process_key(ctx, shift_release);
    ASSERT_STATUS_ICON(capture, "typio-rime-latin-symbolic");

    typio_input_context_focus_out(ctx);
    typio_input_context_focus_in(ctx);

    const TypioKeyboardEngineMode *mode = typio_instance_get_last_keyboard_mode(instance);
    ASSERT_NOT_NULL(mode);
    ASSERT_STR_EQ(mode->icon_name, "typio-rime-latin-symbolic");

    typio_key_event_free(shift_press);
    typio_key_event_free(shift_release);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(engine_switch_preserves_latin_mode_within_context) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *shift_press;
    TypioKeyEvent *shift_release;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);
    typio_instance_set_status_icon_changed_callback(instance, capture_status_icon, &capture);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_focus_in(ctx);

    shift_press = bare_shift_event(TYPIO_EVENT_KEY_PRESS);
    shift_release = bare_shift_event(TYPIO_EVENT_KEY_RELEASE);
    ASSERT_NOT_NULL(shift_press);
    ASSERT_NOT_NULL(shift_release);

    (void)typio_input_context_process_key(ctx, shift_press);
    (void)typio_input_context_process_key(ctx, shift_release);
    ASSERT_STATUS_ICON(capture, "typio-rime-latin-symbolic");

    TypioRegistry *registry = typio_instance_get_registry(instance);
    ASSERT_NOT_NULL(registry);
    ASSERT_EQ(typio_registry_set_active_keyboard(registry, "basic"), TYPIO_OK);
    ASSERT_EQ(typio_registry_set_active_keyboard(registry, "rime"), TYPIO_OK);

    const TypioKeyboardEngineMode *mode = typio_instance_get_last_keyboard_mode(instance);
    ASSERT_NOT_NULL(mode);
    ASSERT_STR_EQ(mode->icon_name, "typio-rime-latin-symbolic");

    typio_key_event_free(shift_press);
    typio_key_event_free(shift_release);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(selection_navigation_only_updates_candidates) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *n_key;
    TypioKeyEvent *i_key;
    TypioKeyEvent *down_key;
    char *preedit_before = nullptr;
    uint64_t signature_before;
    int selected_before;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_set_composition_callback(ctx, capture_composition, &capture);
    typio_input_context_focus_in(ctx);

    n_key = key_event_for_char('n');
    i_key = key_event_for_char('i');
    down_key = keysym_press_event(116, TYPIO_KEY_Down);
    ASSERT_NOT_NULL(n_key);
    ASSERT_NOT_NULL(i_key);
    ASSERT_NOT_NULL(down_key);

    ASSERT(typio_input_context_process_key(ctx, n_key));
    ASSERT(typio_input_context_process_key(ctx, i_key));
    ASSERT(capture.preedit_text != nullptr);
    ASSERT(capture.candidate_count > 1);
    ASSERT(capture.host_managed_selection & TYPIO_HOST_SEL_NAVIGATE);
    ASSERT(capture.host_managed_selection & TYPIO_HOST_SEL_COMMIT);
    ASSERT(capture.host_managed_selection & TYPIO_HOST_SEL_INDEX_PICK);

    preedit_before = strdup(capture.preedit_text);
    ASSERT_NOT_NULL(preedit_before);
    signature_before = capture.candidate_signature;
    selected_before = capture.candidate_selected;
    ASSERT(signature_before != 0);
    ASSERT(selected_before >= 0);

    reset_update_counters(&capture);

    ASSERT(typio_input_context_process_key(ctx, down_key));
    /* Navigation re-syncs the full context: the preedit is re-sent unchanged
     * (callback fires once with identical text) and the candidate list keeps
     * the same content while only the highlighted index moves. The unchanged
     * preedit text is what lets the frontend skip the app round-trip. */
    ASSERT_EQ(capture.composition_callback_count, 1);
    ASSERT(capture.preedit_text != nullptr);
    ASSERT_STR_EQ(capture.preedit_text, preedit_before);
    ASSERT_EQ(capture.candidate_signature, signature_before);
    ASSERT(capture.candidate_selected != selected_before);

    free(preedit_before);
    typio_key_event_free(n_key);
    typio_key_event_free(i_key);
    typio_key_event_free(down_key);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}


TEST(invalid_configured_schema_falls_back_to_available_schema) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"chinese\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_set_composition_callback(ctx, capture_composition, &capture);
    typio_input_context_focus_in(ctx);

    TypioKeyEvent *n_key = key_event_for_char('n');
    TypioKeyEvent *i_key = key_event_for_char('i');
    ASSERT_NOT_NULL(n_key);
    ASSERT_NOT_NULL(i_key);

    ASSERT(typio_input_context_process_key(ctx, n_key));
    ASSERT(typio_input_context_process_key(ctx, i_key));
    ASSERT(capture.candidate_count > 0 || (capture.preedit_text && *capture.preedit_text));

    const TypioKeyboardEngineMode *mode = typio_instance_get_last_keyboard_mode(instance);
    ASSERT_NOT_NULL(mode);
    ASSERT_NOT_NULL(mode->id);
    ASSERT_STR_EQ(mode->id, "typio_test");

    typio_key_event_free(n_key);
    typio_key_event_free(i_key);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(set_active_mode_restores_native_composition) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_set_composition_callback(ctx, capture_composition, &capture);
    typio_input_context_focus_in(ctx);

    ASSERT_EQ(typio_input_context_set_active_mode(ctx, "typio_test:ascii"), TYPIO_OK);
    const TypioKeyboardEngineMode *mode = typio_instance_get_last_keyboard_mode(instance);
    ASSERT_NOT_NULL(mode);
    ASSERT_NOT_NULL(mode->id);
    ASSERT_STR_EQ(mode->id, "typio_test:ascii");

    ASSERT_EQ(typio_input_context_set_active_mode(ctx, "typio_test"), TYPIO_OK);
    mode = typio_instance_get_last_keyboard_mode(instance);
    ASSERT_NOT_NULL(mode);
    ASSERT_NOT_NULL(mode->id);
    ASSERT_STR_EQ(mode->id, "typio_test");

    TypioKeyEvent *n_key = key_event_for_char('n');
    TypioKeyEvent *i_key = key_event_for_char('i');
    ASSERT_NOT_NULL(n_key);
    ASSERT_NOT_NULL(i_key);
    ASSERT(typio_input_context_process_key(ctx, n_key));
    ASSERT(typio_input_context_process_key(ctx, i_key));
    ASSERT(capture.candidate_count > 0 || (capture.preedit_text && *capture.preedit_text));

    typio_key_event_free(n_key);
    typio_key_event_free(i_key);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(bare_shift_during_composition_commits_and_toggles) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *n_key;
    TypioKeyEvent *i_key;
    TypioKeyEvent *shift_press;
    TypioKeyEvent *shift_release;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);
    typio_instance_set_status_icon_changed_callback(instance, capture_status_icon, &capture);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_set_commit_callback(ctx, capture_commit, &capture);
    typio_input_context_set_composition_callback(ctx, capture_composition, &capture);
    typio_input_context_focus_in(ctx);

    n_key = key_event_for_char('n');
    i_key = key_event_for_char('i');
    ASSERT_NOT_NULL(n_key);
    ASSERT_NOT_NULL(i_key);

    ASSERT(typio_input_context_process_key(ctx, n_key));
    ASSERT(typio_input_context_process_key(ctx, i_key));
    ASSERT(capture.candidate_count > 0 || (capture.preedit_text && *capture.preedit_text));

    free_capture(&capture);

    shift_press = bare_shift_event(TYPIO_EVENT_KEY_PRESS);
    shift_release = bare_shift_event(TYPIO_EVENT_KEY_RELEASE);
    ASSERT_NOT_NULL(shift_press);
    ASSERT_NOT_NULL(shift_release);

    ASSERT(typio_input_context_process_key(ctx, shift_press));
    ASSERT(typio_input_context_process_key(ctx, shift_release));

    ASSERT(capture.commit_text != nullptr);
    ASSERT_STR_EQ(capture.commit_text, "ni");

    ASSERT_STATUS_ICON(capture, "typio-rime-latin-symbolic");

    const TypioPreedit *preedit = typio_input_context_get_preedit(ctx);
    ASSERT(preedit == nullptr || preedit->segment_count == 0);

    typio_key_event_free(n_key);
    typio_key_event_free(i_key);
    typio_key_event_free(shift_press);
    typio_key_event_free(shift_release);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

TEST(shift_symbol_preserves_shifted_keysym) {
    char temp_root[] = "/tmp/typio-rime-test-XXXXXX";
    char config_dir[1024];
    char data_dir[1024];
    char state_dir[1024];
    char config_path[1024];
    TypioInstanceConfig config = {};
    CaptureState capture = {};
    TypioKeyEvent *n_key;
    TypioKeyEvent *i_key;
    TypioKeyEvent *shift_slash;

    ASSERT_NOT_NULL(mkdtemp(temp_root));
    ASSERT(snprintf(config_dir, sizeof(config_dir), "%s/config", temp_root) < (int)sizeof(config_dir));
    ASSERT(snprintf(data_dir, sizeof(data_dir), "%s/data", temp_root) < (int)sizeof(data_dir));
    ASSERT(snprintf(state_dir, sizeof(state_dir), "%s/state", temp_root) < (int)sizeof(state_dir));
    ASSERT(snprintf(config_path, sizeof(config_path), "%s/core.toml", config_dir) < (int)sizeof(config_path));

    ASSERT(ensure_dir(config_dir));
    ASSERT(ensure_dir(data_dir));
    ASSERT(ensure_dir(state_dir));
    ASSERT(ensure_rime_user_data(data_dir));
    ASSERT(write_file(config_path,
                      "default_engine = \"rime\"\n"
                      "[engines.rime]\n"
                      "schema = \"typio_test\"\n"));

    config.config_dir = config_dir;
    config.data_dir = data_dir;
    config.state_dir = state_dir;

    TypioInstance *instance = typio_instance_new_with_config(&config);
    ASSERT_NOT_NULL(instance);
    ASSERT_EQ(typio_instance_init(instance), TYPIO_OK);
    ASSERT_EQ(register_test_engines(instance, &config), 2);
    ASSERT_EQ(typio_registry_set_active_keyboard(typio_instance_get_registry(instance), "rime"), TYPIO_OK);

    TypioInputContext *ctx = typio_instance_create_context(instance);
    ASSERT_NOT_NULL(ctx);
    typio_input_context_set_commit_callback(ctx, capture_commit, &capture);
    typio_input_context_set_composition_callback(ctx, capture_composition, &capture);
    typio_input_context_focus_in(ctx);

    n_key = key_event_for_char('n');
    i_key = key_event_for_char('i');
    ASSERT_NOT_NULL(n_key);
    ASSERT_NOT_NULL(i_key);

    ASSERT(typio_input_context_process_key(ctx, n_key));
    ASSERT(typio_input_context_process_key(ctx, i_key));
    ASSERT(capture.candidate_count > 0 || (capture.preedit_text && *capture.preedit_text));

    free_capture(&capture);

    shift_slash = shifted_symbol_event(61, '?', '/');
    ASSERT_NOT_NULL(shift_slash);

    bool handled = typio_input_context_process_key(ctx, shift_slash);
    ASSERT(handled);
    ASSERT(capture.commit_text != nullptr);
    ASSERT(strstr(capture.commit_text, "\xef\xbc\x9f") != nullptr);

    typio_key_event_free(n_key);
    typio_key_event_free(i_key);
    typio_key_event_free(shift_slash);
    free_capture(&capture);
    typio_instance_destroy_context(instance, ctx);
    typio_instance_free(instance);
}

int main(void) {
    setenv("TYPIO_RIME_SYNC_DEPLOY", "1", 1);
    printf("Running rime integration tests:\n");
    run_test_load_and_compose();
    run_test_switch_to_rime_first_shift_toggles_latin_mode();
    run_test_switch_back_to_rime_first_shift_toggles_latin_mode();
    run_test_refocus_preserves_latin_mode();
    run_test_engine_switch_preserves_latin_mode_within_context();
    run_test_selection_navigation_only_updates_candidates();
    run_test_invalid_configured_schema_falls_back_to_available_schema();
    run_test_set_active_mode_restores_native_composition();
    run_test_bare_shift_during_composition_commits_and_toggles();
    run_test_shift_symbol_preserves_shifted_keysym();
    printf("\nPassed %d/%d tests\n", tests_passed, tests_run);
    return 0;
}
