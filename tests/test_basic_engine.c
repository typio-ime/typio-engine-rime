#include "typio/abi/engine_protocol.h"

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bool send_response(uint64_t request_id, const char *payload) {
    return typio_engine_protocol_send_response(
        TYPIO_ENGINE_PROTOCOL_FD,
        request_id,
        payload,
        strlen(payload));
}

static bool handle_request(const TypioEngineProtocolFrame *frame) {
    const char *line = (const char *)frame->payload;

    if (!line) {
        return send_response(frame->request_id, "ERR\tmissing request\nEND\n");
    }
    if (strcmp(line, "shutdown") == 0) {
        return false;
    }
    if (strncmp(line, "process-key", strlen("process-key")) == 0) {
        (void)send_response(frame->request_id, "RESULT\tNOT_HANDLED\nEND\n");
        return true;
    }
    if (strcmp(line, "availability") == 0) {
        (void)send_response(frame->request_id, "AVAILABILITY\tREADY\nEND\n");
        return true;
    }

    (void)send_response(frame->request_id, "OK\nEND\n");
    return true;
}

int main(void) {
    int protocol_fd = TYPIO_ENGINE_PROTOCOL_FD;
    const char *fd_env = getenv("TYPIO_ENGINE_FD");
    if (fd_env && *fd_env) {
        protocol_fd = (int)strtol(fd_env, NULL, 10);
    }

    if (!typio_engine_protocol_send_hello(protocol_fd, "basic", "keyboard")) {
        return 1;
    }

    TypioEngineProtocolFrame host_hello;
    if (!typio_engine_protocol_read_frame(protocol_fd, &host_hello) ||
        host_hello.message_type != TYPIO_ENGINE_PROTOCOL_HOST_HELLO) {
        typio_engine_protocol_frame_free(&host_hello);
        return 1;
    }
    typio_engine_protocol_frame_free(&host_hello);

    while (true) {
        TypioEngineProtocolFrame frame;
        if (!typio_engine_protocol_read_frame(protocol_fd, &frame)) {
            break;
        }
        bool keep_running = true;
        if (frame.message_type == TYPIO_ENGINE_PROTOCOL_REQUEST) {
            keep_running = handle_request(&frame);
        } else {
            (void)typio_engine_protocol_send_error(
                protocol_fd,
                frame.request_id,
                "expected request");
        }
        typio_engine_protocol_frame_free(&frame);
        if (!keep_running) {
            break;
        }
    }

    return 0;
}
