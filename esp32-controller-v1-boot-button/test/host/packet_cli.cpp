// Host build of src/mesh_packet.cpp: prints the network PDU for the given inputs (all hex).
//   packet_cli ENC_KEY PRIVACY_KEY APP_KEY NID AID IV SEQ SRC DST TTL PAYLOAD
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/mesh_packet.h"

static size_t unhex(const char *s, uint8_t *out) {
    size_t n = strlen(s) / 2;
    for (size_t i = 0; i < n; i++) sscanf(s + 2 * i, "%2hhx", &out[i]);
    return n;
}

int main(int argc, char **argv) {
    if (argc != 12) {
        fprintf(stderr, "usage: %s ENC PRIV APP NID AID IV SEQ SRC DST TTL PAYLOAD\n", argv[0]);
        return 2;
    }
    uint8_t enc[16], priv[16], app[16], payload[32], pdu[MESH_MAX_PDU];
    unhex(argv[1], enc);
    unhex(argv[2], priv);
    unhex(argv[3], app);
    MeshKeys keys = {(uint8_t)strtoul(argv[4], 0, 16), (uint8_t)strtoul(argv[5], 0, 16),
                     (uint32_t)strtoul(argv[6], 0, 16), enc, priv, app};
    size_t len = unhex(argv[11], payload);
    size_t n = meshBuildAccessPdu(keys, strtoul(argv[7], 0, 16), strtoul(argv[8], 0, 16),
                                  strtoul(argv[9], 0, 16), strtoul(argv[10], 0, 16), payload, len, pdu);
    if (n == 0) return 1;
    for (size_t i = 0; i < n; i++) printf("%02x", pdu[i]);
    printf("\n");
    return 0;
}
