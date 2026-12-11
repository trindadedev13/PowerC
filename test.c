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

/////// Calculator ///////
// Here we implement 
int Calculator.withValue (Calculator *self, MultiplyCallback cb)
{
    return (self->value = cb (self->value));
}

/////// Car ///////
// here we implement
// yes, you have to use 'struct' tag here
// ik it's ugly, so you can just use typedef like in Calculator
void struct car_t.run(struct car_t *self)
{
    puts("Running...");
}