#include "XmlClsVersion.h"
#include <stdio.h>
#include <string.h>

/** @brief Check the C ABI from a C client without creating a document. */
int main(void)
{
    const char* version = XmlCls_Version();
    printf("XmlCls headers %s, loaded library %s\n",
           XMLCLS_VERSION, version ? version : "(null)");
    if (!version || strcmp(version, XMLCLS_VERSION) != 0) {
        fputs("FAIL  XmlCls version mismatch\n", stderr);
        return 1;
    }
    return 0;
}
