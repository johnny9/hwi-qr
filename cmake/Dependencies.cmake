find_package(Qt6 6.5 REQUIRED COMPONENTS Core Concurrent Multimedia Widgets)

# Canonical upstream zxing-cpp pin. A packaged or depends-built copy is preferred
# so distributions retain control of updates; the URL and digest are recorded for
# reproducible source builds.
set(HWI_QR_ZXING_URL
    "https://github.com/zxing-cpp/zxing-cpp/archive/1a5337abde0be7aef84907f5f1ca3ed09d34f713.tar.gz"
    CACHE STRING "Pinned canonical zxing-cpp source")
set(HWI_QR_ZXING_SHA256
    "648a8472b591777117e76325d9fcd1a810697bdf2528c10c50b8c5fb9aa57e4e"
    CACHE STRING "Pinned zxing-cpp source digest")
find_package(ZXing CONFIG REQUIRED)

# Canonical Blockchain Commons bc-ur pin. The application applies additional
# limits before handing any camera data to the decoder and should be linked to a
# build carrying packaging/bc-ur-bound-fountain-decoder.patch.
set(HWI_QR_BCUR_URL
    "https://github.com/BlockchainCommons/bc-ur/archive/4479fb81b2350ae8bafa042a5572b9c64c2c32ca.tar.gz"
    CACHE STRING "Pinned canonical bc-ur source")
set(HWI_QR_BCUR_SHA256
    "b02ad7a465eeca2f7aa4ab7b38f6bd0b4625cff44b916a30e957533ebc95a2f1"
    CACHE STRING "Pinned bc-ur source digest")
find_path(BC_UR_INCLUDE_DIR bc-ur/ur.hpp REQUIRED)
find_library(BC_UR_LIBRARY NAMES bc-ur REQUIRED)
add_library(bc_ur STATIC IMPORTED GLOBAL)
set_target_properties(bc_ur PROPERTIES
    IMPORTED_LOCATION "${BC_UR_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${BC_UR_INCLUDE_DIR}")

find_path(QRENCODE_INCLUDE_DIR qrencode.h REQUIRED)
find_library(QRENCODE_LIBRARY NAMES qrencode REQUIRED)
add_library(QRencode::QRencode UNKNOWN IMPORTED)
set_target_properties(QRencode::QRencode PROPERTIES
    IMPORTED_LOCATION "${QRENCODE_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${QRENCODE_INCLUDE_DIR}")
