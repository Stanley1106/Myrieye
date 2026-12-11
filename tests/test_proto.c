#include "myrieye/proto.h"

#include "t.h"

static void test_op_names(void)
{
    T_EQ_STR(my_op_name(MY_OP_EXEC_RESULT), "EXEC_RESULT");
    T_EQ_STR(my_op_name(MY_OP_HELLO), "HELLO");
    T_EQ_STR(my_op_name(0x1234), "UNKNOWN");
    T_EQ_U(my_op_max_body(MY_OP_HEARTBEAT), 64u);
    T_EQ_U(my_op_max_body(0x1234), MY_MAX_BODY);
}

int main(void)
{
    T_RUN(test_op_names);
    T_DONE();
}
