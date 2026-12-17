#pragma once

/** @brief Release of the installed headers. Also used to build the library. */
#define XMLCLS_VERSION "1.0.0"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Return the version of the loaded XmlCls C ABI library.
 * @return Borrowed, immutable ASCII string, valid until the library is unloaded.
 */
const char* XmlCls_Version(void);

#ifdef __cplusplus
}
#endif
