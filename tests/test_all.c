#include <stdio.h>
#include "map.h"
#include "mq.h"
#include "queue.h"
#include "array.h"

int main(void)
{
    map_test();
    mq_test();
    queue_test();
    array_test();
    printf("cbase tests done\n");
    return 0;
}
