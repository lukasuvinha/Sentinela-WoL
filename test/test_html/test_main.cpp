// Testes de html.h. Rodam no PC: pio test -e native
#include <string.h>
#include <unity.h>

#include "html.h"

static char saida[64];
void setUp() { memset(saida, '#', sizeof(saida)); }
void tearDown() {}

static const char* escapar(const char* s, size_t cap = sizeof(saida)) {
  escaparHtml(saida, cap, s);
  return saida;
}

void texto_comum_nao_muda() {
  TEST_ASSERT_EQUAL_STRING("servidor-1", escapar("servidor-1"));
  TEST_ASSERT_EQUAL_STRING("", escapar(""));
}
void ataque_nome_com_script_vira_texto() {
  TEST_ASSERT_EQUAL_STRING("&lt;script&gt;", escapar("<script>"));
  TEST_ASSERT_EQUAL_STRING("a&#39; b&quot; c&amp;d", escapar("a' b\" c&d"));
}
// Cortar no meio de "&lt;" deixaria lixo na pagina: ou cabe inteiro, ou para.
void corte_nunca_cai_no_meio_de_um_sinal() {
  TEST_ASSERT_EQUAL_STRING("ab", escapar("ab<", 6));
  TEST_ASSERT_EQUAL_STRING("ab&lt;", escapar("ab<", 7));
  TEST_ASSERT_EQUAL_CHAR('#', saida[7]);
  TEST_ASSERT_EQUAL_STRING("", escapar("abc", 1));
}
int main() {
  UNITY_BEGIN();
  RUN_TEST(texto_comum_nao_muda);
  RUN_TEST(ataque_nome_com_script_vira_texto);
  RUN_TEST(corte_nunca_cai_no_meio_de_um_sinal);
  return UNITY_END();
}
