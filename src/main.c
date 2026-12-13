#include "diagnostic.h"

void main(void)
{
    diagnostic_init();
    for (;;)
        diagnostic_poll();
}
