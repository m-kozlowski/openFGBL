#ifndef OPENFGBL_VERSION_H
#define OPENFGBL_VERSION_H

#include <stdint.h>

#define OPENFGBL_MAJOR 0
#define OPENFGBL_MINOR 12
#define OPENFGBL_PATCH 0
#define OPENFGBL_NAME "OpenFGBL"
#define OPENFGBL_STR_(x) #x
#define OPENFGBL_STR(x) OPENFGBL_STR_(x)
#define OPENFGBL_BUILD_ID OPENFGBL_NAME " " OPENFGBL_STR(OPENFGBL_MAJOR) "." \
                          OPENFGBL_STR(OPENFGBL_MINOR) "." OPENFGBL_STR(OPENFGBL_PATCH)

_Static_assert(sizeof(OPENFGBL_BUILD_ID) <= 17, "build ID exceeds CAN INFO field");

typedef struct {
    char magic[8];
    uint8_t major, minor, patch, policy;
} OpenFgblManifest;

_Static_assert(sizeof(OpenFgblManifest) == 12, "OpenFGBL manifest layout");

#endif
