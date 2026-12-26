#include <bharat/bsys/backend.h>

/* The backend that this library was built for */
extern const bh_bsys_backend_ops_t bh_libc_default_backend;

static const bh_bsys_backend_ops_t *g_backend = &bh_libc_default_backend;

void bh_bsys_register_backend(const bh_bsys_backend_ops_t *ops) { g_backend = ops; }
const bh_bsys_backend_ops_t *bh_bsys_get_backend(void) { return g_backend; }
