#include "jungle/error.h"
#include "test_util.h"

int main(void) {
    jg_error e;
    e.msg[0] = 'x';
    jg_error_set(&e, "code %d", 7);
    CHECK(e.msg[0] == 'c');
    jg_error_set(NULL, "must not crash");  /* NULL is legal */
    return 0;
}
