#include <stdio.h>
#include "test.h"

int
main (void)
{
    Calculator c = { 0 };
    c.withValue (@lambda[&c](int value) {
        return value + 2;
    });
    printf ("c.value = %d\n", c.value);
    return 0;
}

int Calculator.withValue (Calculator *self, MultiplyCallback cb)
{
    return (self->value = cb (self->value));
}
