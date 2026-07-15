/**
 * @file rime_engine.c
 * @brief Rime engine entry point and TypioEngineBaseOps + TypioKeyboardEngineOps implementation
 *
 * Integration with librime 1.16.1:
 *   - Uses set_notification_handler for deploy / option events instead of
 *     polling is_maintenance_mode().
 *   - Removes defensive NULL checks on api function pointers (librime 1.0+
 *     guarantees their existence after setup()).
 *   - Logs the linked librime version on init for troubleshooting.
 */

#include "rime_internal.h"
#include <stddef.h>

/* -------------------------------------------------------------------------- */
/* librime notification handler                                               */
/* -------------------------------------------------------------------------- */

static void typio_rime_notification(void *context_object,
                                     RimeSessionId session_id,
                                     const char *message_type,
                                     const char *message_value) {
    TypioRimeState *state = context_object;

    if (!state || !message_type || !message_value) {
        return;
    }

    if (strcmp(message_type, "deploy") == 0) {
        if (strcmp(message_value, "start") == 0) {
            typio_log_info("Rime: deployment started");
            state->maintenance_done = false;
            typio_rime_set_availability(state,
                                        TYPIO_ENGINE_PREPARING,
                                        "Rime deployment in progress");
        } else if (strcmp(message_value, "success") == 0) {
            state->maintenance_done = true;
            typio_log_info("Rime: deployment finished");
            typio_rime_set_availability(state, TYPIO_ENGINE_READY, NULL);
            /* Deploy is done; if a context is already focused, create its
             * session and publish mode so the host indicator updates
             * immediately rather than waiting for the next key press. */
            if (state->engine && state->engine->instance) {
                TypioInputContext *focused =
                    typio_instance_get_focused_context(state->engine->instance);
                if (focused) {
                    TypioRimeSession *session =
                        typio_rime_get_session(state->engine, focused, true);
                    if (session) {
                        typio_rime_publish_status(state->engine, session->session_id);
                    }
                }
            }
        } else if (strcmp(message_value, "failure") == 0) {
            typio_log_error("Rime: deployment failed");
            typio_rime_set_availability(state,
                                        TYPIO_ENGINE_FAILED,
                                        "Rime deployment failed");
        }
        return;
    }

    if (strcmp(message_type, "option") == 0) {
        if (strcmp(message_value, "ascii_mode") == 0) {
            typio_log_info("Rime: switched to English (ascii_mode)");
        } else if (strcmp(message_value, "!ascii_mode") == 0) {
            typio_log_info("Rime: switched to Chinese (native mode)");
        }
        if (state->engine) {
            typio_rime_publish_status(state->engine, session_id);
        }
        return;
    }

    if (strcmp(message_type, "schema") == 0) {
        typio_log_info("Rime: schema changed to %s", message_value);
        if (state->engine) {
            typio_rime_publish_status(state->engine, session_id);
        }
        return;
    }
}

/* -------------------------------------------------------------------------- */
/* TypioEngineBaseOps + TypioKeyboardEngineOps implementation                 */
/* -------------------------------------------------------------------------- */

static TypioResult typio_rime_init(TypioEngine *engine, TypioInstance *instance) {
    TypioRimeState *state;
    TypioResult result;
    const char *rime_version;

    if (!engine || !instance) {
        return TYPIO_ERROR_INVALID_ARGUMENT;
    }

    state = calloc(1, sizeof(*state));
    if (!state) {
        return TYPIO_ERROR_OUT_OF_MEMORY;
    }

    result = typio_rime_load_config(engine, instance, &state->config);
    if (result != TYPIO_OK) {
        free(state);
        return result;
    }

    if (!typio_rime_ensure_dir(state->config.user_data_dir)) {
        typio_rime_free_config(&state->config);
        free(state);
        return TYPIO_ERROR;
    }

    state->engine = engine;
    state->availability = TYPIO_ENGINE_UNINITIALIZED;
    state->availability_reason = "Rime initializing";
    state->api = rime_get_api();

    /* Build the provisional default mode from the configured schema so the
     * host always receives a non-empty mode id even before the first
     * session is created (deploy still running). The cache is rebuilt if
     * the schema changes. */
    {
        TypioRimeState *s = state;
        TypioKeyboardEngineMode m = {
            .id = (s->config.schema && *s->config.schema) ? s->config.schema : "",
            .label = NULL,
            .display_label = "中",
            .icon_name = "typio-rime-symbolic",
            .profile_id = NULL,
            .profile_label = NULL,
            .description = NULL,
            .salience = TYPIO_STATUS_SALIENCE_NOTABLE,
        };
        s->default_mode_cache = m;
    }
    if (!state->api) {
        typio_rime_free_config(&state->config);
        free(state);
        return TYPIO_ERROR;
    }

    /* Log linked librime version for troubleshooting */
    rime_version = state->api->get_version();
    typio_log_info("librime version: %s", rime_version ? rime_version : "unknown");

    memset(&state->traits, 0, sizeof(state->traits));
    RIME_STRUCT_INIT(RimeTraits, state->traits);
    state->traits.shared_data_dir = state->config.shared_data_dir;
    state->traits.user_data_dir = state->config.user_data_dir;
    state->traits.distribution_name = "Typio";
    state->traits.distribution_code_name = "typio";
    state->traits.distribution_version = TYPIO_ENGINE_RIME_VERSION;
    state->traits.app_name = "rime.typio";
    state->traits.min_log_level = 1;

    /* librime requires setup() before any other API call. Register the
     * notification handler after setup() but before initialize()/maintenance,
     * so we still receive deploy start/success/failure events. */
    state->api->setup(&state->traits);
    state->api->set_notification_handler(typio_rime_notification, state);
    state->api->initialize(&state->traits);

    state->initialized = true;
    typio_rime_set_availability(state,
                                TYPIO_ENGINE_PREPARING,
                                "Rime deployment check in progress");

    /* Kick off deployment if needed */
    typio_rime_ensure_deployed(state);

    typio_engine_set_user_data(engine, state);
    return TYPIO_OK;
}

/* Quiesce librime's background work before the host tears anything down.
 *
 * Deployment runs on a librime-owned thread that calls back into
 * typio_rime_notification → typio_instance_notify_engine_availability. If that
 * fires while the host is freeing the instance, two threads race the instance
 * state (double-free). Detaching the handler first makes any in-flight
 * notification a no-op; joining the maintenance thread then guarantees no
 * librime thread is live when the host frees contexts/state. Idempotent. */
static void typio_rime_deactivate(TypioEngine *engine) {
    TypioRimeState *state = typio_engine_get_user_data(engine);

    if (!state || !state->api) {
        return;
    }

    state->api->set_notification_handler(nullptr, nullptr);
    state->api->join_maintenance_thread();
}

static void typio_rime_destroy(TypioEngine *engine) {
    TypioRimeState *state = typio_engine_get_user_data(engine);

    if (!state) {
        return;
    }

    if (state->initialized) {
        state->api->finalize();
    }

    typio_rime_free_config(&state->config);
    free(state);
    typio_engine_set_user_data(engine, nullptr);
}

static void typio_rime_focus_in(TypioEngine *engine, TypioInputContext *ctx) {
    TypioRimeSession *session = typio_rime_get_session(engine, ctx, true);
    if (session) {
        typio_rime_reset_shift_state(session);
        typio_rime_publish_status(engine, session->session_id);
        typio_rime_sync_context(session, ctx);
    }
}

static void typio_rime_reset(TypioEngine *engine, TypioInputContext *ctx) {
    TypioRimeSession *session = typio_rime_get_session(engine, ctx, false);

    if (!session) {
        typio_rime_clear_state(ctx);
        return;
    }

    typio_rime_reset_shift_state(session);
    session->state->api->clear_composition(session->session_id);
    typio_rime_clear_state(ctx);
    typio_rime_publish_status(engine, session->session_id);
}

static void typio_rime_focus_out(TypioEngine *engine, TypioInputContext *ctx) {
    /* Focus loss ends composition, not the context-owned Rime session. */
    typio_rime_reset(engine, ctx);
}

static TypioEngineAvailability typio_rime_availability(TypioEngine *engine) {
    TypioRimeState *state = typio_engine_get_user_data(engine);

    if (!state) {
        return TYPIO_ENGINE_UNINITIALIZED;
    }
    return state->availability;
}

static TypioKeyProcessResult typio_rime_process_key(TypioKeyboardEngine *engine,
                                                     TypioInputContext *ctx,
                                                     const TypioKeyEvent *event) {
    TypioEngine *base = (TypioEngine *)engine;
    TypioRimeSession *session;
    bool handled;
    bool committed;
    bool composing;
    bool is_release;
    uint32_t rime_mask;

    if (!engine || !ctx || !event) {
        return TYPIO_KEY_NOT_HANDLED;
    }

    if (typio_rime_availability(base) != TYPIO_ENGINE_READY) {
        return TYPIO_KEY_HANDLED;
    }

    is_release = (event->type == TYPIO_EVENT_KEY_RELEASE);

    if (!is_release && typio_key_event_is_escape(event)) {
        const TypioPreedit *preedit = typio_input_context_get_preedit(ctx);

        if (preedit && preedit->segment_count > 0) {
            typio_rime_reset(base, ctx);
            return TYPIO_KEY_HANDLED;
        }

        return TYPIO_KEY_NOT_HANDLED;
    }

    session = typio_rime_get_session(base, ctx, true);
    if (!session) {
        return TYPIO_KEY_HANDLED;
    }

    /* Bare Shift: engine-managed, bypasses librime's ascii_composer. */
    if (typio_rime_is_shift_keysym(event->keysym)) {
        return typio_rime_handle_bare_shift(base, session, ctx, is_release);
    }
    if (!is_release) {
        session->shift_only = false;
    }

    rime_mask = typio_rime_modifiers_to_mask(event->modifiers);
    if (is_release) {
        rime_mask |= TYPIO_RIME_RELEASE_MASK;
    }

    uint32_t rime_keysym = typio_rime_translate_keysym(event);

    handled = session->state->api->process_key(
        session->session_id,
        (int)rime_keysym,
        (int)rime_mask);

    if (!handled) {
        return TYPIO_KEY_NOT_HANDLED;
    }

    committed = typio_rime_flush_commit(session, ctx);
    composing = typio_rime_sync_context(session, ctx);

    if (committed) {
        return TYPIO_KEY_COMMITTED;
    }
    if (composing) {
        return TYPIO_KEY_COMPOSING;
    }
    return TYPIO_KEY_HANDLED;
}

static TypioResult typio_rime_commit_candidate(TypioKeyboardEngine *engine,
                                               TypioInputContext *ctx,
                                               int candidate_index) {
    TypioEngine *base = (TypioEngine *)engine;
    TypioRimeSession *session;
    bool committed;

    if (!engine || !ctx || candidate_index < 0) {
        return TYPIO_ERROR_INVALID_ARGUMENT;
    }

    if (typio_rime_availability(base) != TYPIO_ENGINE_READY) {
        return TYPIO_ERROR_ENGINE_NOT_AVAILABLE;
    }

    session = typio_rime_get_session(base, ctx, false);
    if (!session) {
        return TYPIO_ERROR_NOT_FOUND;
    }

    if (!session->state->api->select_candidate_on_current_page(
            session->session_id, (size_t)candidate_index)) {
        return TYPIO_ERROR_NOT_FOUND;
    }

    committed = typio_rime_flush_commit(session, ctx);
    if (!committed) {
        (void)typio_rime_sync_context(session, ctx);
        return TYPIO_ERROR;
    }

    (void)typio_rime_sync_context(session, ctx);
    return TYPIO_OK;
}

static void typio_rime_apply_runtime_config(TypioEngine *engine) {
    TypioInputContext *ctx;
    TypioRimeSession *session;

    if (!engine || !engine->instance) {
        return;
    }

    ctx = typio_instance_get_focused_context(engine->instance);
    if (!ctx) {
        return;
    }

    /* Use create=true: after a deploy, the deploy_id mismatch causes
     * get_session to recreate it fresh with the new compiled data.
     * For a plain config reload there is no deploy_id change and the existing
     * valid session is returned as before. */
    session = typio_rime_get_session(engine, ctx, true);
    if (!session) {
        return;
    }

    session->state->api->clear_composition(session->session_id);

    if (!typio_rime_apply_schema(session)) {
        return;
    }

    typio_rime_sync_context(session, ctx);
}

TypioResult typio_rime_reload_config(TypioEngine *engine) {
    TypioRimeState *state = typio_engine_get_user_data(engine);
    TypioConfig *engine_config;
    const char *schema;

    if (!state) {
        return TYPIO_ERROR_NOT_INITIALIZED;
    }

    if (!engine->instance) {
        return TYPIO_OK;
    }

    if (state->deploy_requested) {
        state->deploy_requested = false;
        /* librime tracks source changes with second-resolution timestamps.
         * A user can rewrite default.custom.yaml twice within one second,
         * so explicit deploy must invalidate generated YAML to force rebuild. */
        typio_rime_invalidate_generated_yaml(state);
        if (!typio_rime_run_maintenance(state, true)) {
            return TYPIO_ERROR;
        }
        /* Sessions will be invalidated by deploy_id mismatch on next use */
    }

    engine_config = typio_instance_get_engine_config(engine->instance, "rime");
    if (!engine_config) {
        typio_rime_apply_runtime_config(engine);
        return TYPIO_OK;
    }

    /* The engine owns its schema selection (engines.rime.schema). */
    schema = typio_config_get_string(engine_config, "schema", nullptr);
    free(state->config.schema);
    state->config.schema = typio_strdup((schema && *schema) ? schema
                                                            : TYPIO_RIME_DEFAULT_SCHEMA);

    typio_config_free(engine_config);
    typio_rime_apply_runtime_config(engine);
    return TYPIO_OK;
}

/* -------------------------------------------------------------------------- */
/* Engine metadata and entry points                                           */
/* -------------------------------------------------------------------------- */

static const char *const typio_rime_required_caps[] = {
    "preedit", "candidates", NULL,
};

static const char *const typio_rime_optional_caps[] = {
    "prediction", "learning", NULL,
};

static const TypioEngineInfo typio_rime_engine_info = {
    .name = "rime",
    .display_name = "Rime",
    .description = "Chinese input engine powered by librime.",
    .author = "Typio",
    .icon = "typio-rime-symbolic",
    .language = "zh",
    .type = TYPIO_ENGINE_TYPE_KEYBOARD,
    .required_capabilities = typio_rime_required_caps,
    .optional_capabilities = typio_rime_optional_caps,
};

static const TypioEngineBaseOps typio_rime_base_ops = {
    .init = typio_rime_init,
    .destroy = typio_rime_destroy,
    .deactivate = typio_rime_deactivate,
    .focus_in = typio_rime_focus_in,
    .focus_out = typio_rime_focus_out,
    .reset = typio_rime_reset,
    .reload_config = typio_rime_reload_config,
    .on_config_change = typio_rime_on_config_change,
    .availability = typio_rime_availability,
};

static const TypioKeyboardEngineOps typio_rime_keyboard_ops = {
    .process_key = typio_rime_process_key,
    .commit_candidate = typio_rime_commit_candidate,
    .list_modes = typio_rime_list_modes,
    .get_active_mode = typio_rime_get_active_mode,
    .set_active_mode = typio_rime_set_active_mode,
};

static TypioKeyboardEngine *typio_rime_engine_create(void) {
    TypioKeyboardEngine *engine = typio_keyboard_engine_new(&typio_rime_engine_info,
                                                             &typio_rime_base_ops,
                                                             &typio_rime_keyboard_ops);
    if (engine) {
        typio_engine_set_surface_ops(&engine->base, &typio_rime_surface_ops);
    }
    return engine;
}

/* -------------------------------------------------------------------------- */
/* Config schema (ADR-0008)                                                   */
/* -------------------------------------------------------------------------- */
/*
 * Declared before engine initialization so the host knows about rime's knobs without
 * having to instantiate the engine. The librime-runtime schema choices are
 * intentionally not baked in here (they depend on what is installed); the
 * `schema` field is a free-form STRING and the engine validates the choice
 * during `on_config_change` / `reload_config`.
 */

static const TypioConfigField typio_rime_config_fields[] = {
    {
        .key = "engines.rime.schema",
        .type = TYPIO_FIELD_STRING,
        .def.s = "",
        .ui_label = "Schema",
        .ui_section = "rime",
        .runtime_property = NULL,
    },
};

TYPIO__EXTERN_C TYPIO_EXPORT const TypioConfigField *
typio_engine_get_config_schema(size_t *out_count) {
    if (out_count) {
        *out_count = sizeof(typio_rime_config_fields) /
                     sizeof(typio_rime_config_fields[0]);
    }
    return typio_rime_config_fields;
}

TYPIO_KEYBOARD_ENGINE_DEFINE(typio_rime_engine_info, typio_rime_engine_create)
