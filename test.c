#include <stdio.h>
#include "test.h"

int
main (void)
{
    Calculator c = { 0 };
    
    // chama o metodo da Calculadora 
    // passando a closure
    // [&c] = captura &c no env da closure
    c.withValue (@lambda[&c](int value) {
        return value + 5;
    });
    c.withValue (@lambda[&c](int value) {
        return value *2;
    });
    // value é 0 entao 0+2 = 2
    printf ("c.value = %d\n", c.value);
    return 0;
}

/////// Calculator ///////

// aqui a implementação do metodo da Calculadora
int Calculator.withValue (Calculator *self, MultiplyCallback cb)
{
    return (self->value = cb (self->value));
}

/////// Car ///////
// aqui a implementação de car.run
// infelizmente tem que usar esse struct car_t
// a tag da struct, mas é a vida
void struct car_t.run(struct car_t *self)
{
    puts("Running...");
}