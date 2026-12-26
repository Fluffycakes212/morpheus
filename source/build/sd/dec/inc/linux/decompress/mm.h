#include "../../shim.h"
#define malloc(n) dec_alloc(n)
#define free(p) dec_free(p)
#define large_malloc(n) dec_alloc(n)
#define large_free(p) dec_free(p)
