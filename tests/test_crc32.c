#include "myrieye/crc32.h"

#include "t.h"

static void test_crc32_check_value(void)
{
    T_EQ_U(my_crc32(0, "123456789", 9), 0xCBF43926u);
}

static void test_crc32_empty(void)
{
    T_EQ_U(my_crc32(0, "", 0), 0u);
}

static void test_crc32_chain(void)
{
    uint32_t c = my_crc32(0, "1234", 4);
    T_EQ_U(my_crc32(c, "56789", 5), 0xCBF43926u);
}

int main(void)
{
    T_RUN(test_crc32_check_value);
    T_RUN(test_crc32_empty);
    T_RUN(test_crc32_chain);
    T_DONE();
}
