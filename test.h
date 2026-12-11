#pragma once

#closure int MultiplyCallback(int);

typedef struct
{
    int value;

    // definido aqui
    // implementado no test.c
    int withValue (Calculator *self, MultiplyCallback cb);
} Calculator;

struct weel_t
{
    unsigned char health;
};

struct car_t
{
    // tambem da pra implementar direto no .h
    struct weel_t get_weel(struct car_t *_)
    {
        return (struct weel_t){255};
    }

    void run(struct car_t *self);
};
