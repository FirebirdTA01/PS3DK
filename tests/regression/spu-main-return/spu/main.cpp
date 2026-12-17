/* spu-main-return (SPU side): the constructors of static objects run before
 * main, in the order of their priorities, and a return from main ends the
 * SPU thread with main's value.
 *
 * Returns the number of constructors that ran in order: 3. */
static int order;

struct Step {
    explicit Step(int want) { if (order == want) ++order; }
};

/* defined in the opposite order: the priority decides */
static Step last(2);
static Step second __attribute__((init_priority(300))) (1);
static Step first __attribute__((init_priority(200))) (0);

int main()
{
    return order;
}
