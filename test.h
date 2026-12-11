#pragma once

#closure int MultiplyCallback(int);

typedef struct
{
    int value;

    int withValue (Calculator *self, MultiplyCallback cb)
    {
        return (self->value = cb (self->value));
    }
} Calculator;