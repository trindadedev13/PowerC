#pragma once

#closure int MultiplyCallback(int);

typedef struct
{
    int value;

    // defined in the source file
    int withValue (Calculator *self, MultiplyCallback cb);
} Calculator;

struct weel_t
{
    unsigned char health;
};

struct car_t
{
    // you can also implement the function here
    struct weel_t get_weel(struct car_t *_)
    {
        return (struct weel_t){255};
    }

    // or in a source file
    void run(struct car_t *self);
};
