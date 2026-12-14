#ifndef CORRIDOR_RANGING_H
#define CORRIDOR_RANGING_H

#include <stdbool.h>
#include <stdint.h>

#define CORRIDOR_ANT_DELAY 16385u
#define RANGE_POLL_BYTES 10u

enum range_failure {
    RANGE_POLL_TX_FAILED = 1,
    RANGE_RESPONSE_MISSING,
    RANGE_FINAL_TX_FAILED,
    RANGE_RESULT_MISSING,
    RANGE_DISTANCE_INVALID,
};

/* Return positive mm on success or the negative range_failure value. */
int32_t corridor_range(uint16_t round, uint8_t peer, uint16_t attempt);

/* Process a CRC-valid frame of RANGE_POLL_BYTES + FCS_LEN on the receiver.
 * The radio is idle or has completed that reception when called. */
void corridor_range_handle_poll(uint16_t round, uint8_t own_id);

#endif
