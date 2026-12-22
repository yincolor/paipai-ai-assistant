#include "i18n.h"

#include <glib.h>
#include <string.h>

static void test_set_and_translate(void)
{
    g_assert_true(ada_i18n_set_lang("en"));
    g_assert_cmpint(ada_i18n_lang(), ==, ADA_LANG_EN);
    g_assert_cmpstr(tr("发送"), ==, "Send");
    g_assert_cmpstr(tr("自动压缩"), ==, "Auto compact");
    g_assert_cmpstr(tr("工具"), ==, "Tool");
    g_assert_cmpstr(tr("工具结果"), ==, "Tool result");
    g_assert_cmpstr(tr("[工具] "), ==, "[Tool] ");
    g_assert_cmpstr(tr("[工具结果] "), ==, "[Tool result] ");
    g_assert_cmpstr(tr(" 完成"), ==, " done");
    g_assert_cmpstr(tr(" 失败"), ==, " failed");
    g_assert_cmpstr(tr("unknown-string"), ==, "unknown-string");

    g_assert_true(ada_i18n_set_lang("zh_CN"));
    g_assert_cmpint(ada_i18n_lang(), ==, ADA_LANG_ZH);
    g_assert_cmpstr(tr("发送"), ==, "发送");
    g_assert_false(ada_i18n_set_lang("fr"));
}

static void test_arg_parsing(void)
{
    char *argv_store[] = { (char *)"app", (char *)"--lang", (char *)"zh",
                           (char *)"--foo", NULL };
    char **argv = argv_store;
    int argc = 4;
    ada_i18n_init(&argc, &argv);
    g_assert_cmpint(argc, ==, 2);
    g_assert_cmpstr(argv[1], ==, "--foo");
    g_assert_cmpint(ada_i18n_lang(), ==, ADA_LANG_ZH);

    char *argv_store2[] = { (char *)"app", (char *)"--lang=en", NULL };
    char **argv2 = argv_store2;
    int argc2 = 2;
    ada_i18n_init(&argc2, &argv2);
    g_assert_cmpint(argc2, ==, 1);
    g_assert_cmpint(ada_i18n_lang(), ==, ADA_LANG_EN);
}

int main(void)
{
    test_set_and_translate();
    test_arg_parsing();
    g_print("test_i18n: OK\n");
    return 0;
}
