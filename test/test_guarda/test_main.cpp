// Testes de integracao: formato + escolha + gravacao, com uma memoria de
// mentira que atravessa "reinicios" e falha de todo jeito que da para
// simular. Rodam no PC: pio test -e native
#include <stdio.h>
#include <string.h>
#include <unity.h>

#include "configuracao_guarda.h"

struct MemoriaFalsa : MemoriaConfig {
  uint8_t dado[2][1024];
  int     tamanho[2];
  int     gravacoes;
  bool    naoAbre;
  bool    cheia;          // recusa gravar e avisa
  bool    mente;          // diz que gravou e nao gravou
  int     cortarEm;       // a luz acaba depois deste tanto de bytes (-1 = nunca)
  bool    semLuz;
  bool    falhaAoLer[2];

  void zerar() {
    memset(dado, 0xFF, sizeof(dado));
    tamanho[0] = tamanho[1] = 0;
    gravacoes = 0;
    naoAbre = cheia = mente = semLuz = falhaAoLer[0] = falhaAoLer[1] = false;
    cortarEm = -1;
  }
  bool abrir() { return !naoAbre; }
  void fechar() {}
  int  ler(int i, uint8_t* destino, int cabe) {
    if (falhaAoLer[i]) return -1;
    if (tamanho[i] <= cabe) memcpy(destino, dado[i], tamanho[i]);
    return tamanho[i];
  }
  bool gravar(int i, const uint8_t* origem, int n) {
    if (semLuz) return false;
    gravacoes++;
    if (cheia) return false;
    if (mente) return true;
    if (cortarEm >= 0 && cortarEm < n) {
      // Pior que a memoria real, que troca o valor de uma vez: aqui a copia
      // fica pela metade.
      memcpy(dado[i], origem, cortarEm);
      tamanho[i] = cortarEm;
      semLuz     = true;
      return false;
    }
    if (cortarEm >= 0) cortarEm -= n;
    memcpy(dado[i], origem, n);
    tamanho[i] = n;
    return true;
  }
};

static MemoriaFalsa mem;
static Config       fabrica;   // o que veio compilado do secrets.h
static Carga        r;

static void preencher(Config& c, const char* senha) {
  memset(&c, 0, sizeof(c));
  strcpy(c.ssid, "rede-de-teste");
  strcpy(c.senha, senha);
  const uint8_t ip[4] = {192, 0, 2, 197}, gw[4] = {192, 0, 2, 1}, ms[4] = {255, 255, 255, 0};
  memcpy(c.ip, ip, 4); memcpy(c.gateway, gw, 4); memcpy(c.mascara, ms, 4);
  c.total = 1;
  strcpy(c.maquinas[0].nome, "servidor");
  const uint8_t mip[4] = {192, 0, 2, 100}, mac[6] = {2, 0, 0, 0, 0, 1};
  memcpy(c.maquinas[0].ip, mip, 4); memcpy(c.maquinas[0].mac, mac, 6);
  c.maquinas[0].bootSegundos = 90;
  c.maquinas[0].intervaloSegundos = 300;
}

static void ligar() {
  mem.semLuz = false; mem.cortarEm = -1; mem.gravacoes = 0;
  carregarConfig(mem, fabrica, r);
}
static void emUso(const char* senha) { TEST_ASSERT_EQUAL_STRING(senha, r.config.senha); }
static void copiasIguaisEBoas(const char* senha) {
  TEST_ASSERT_EQUAL_INT(mem.tamanho[0], mem.tamanho[1]);
  TEST_ASSERT_EQUAL_MEMORY(mem.dado[0], mem.dado[1], mem.tamanho[0]);
  Config c; uint32_t o, im;
  TEST_ASSERT_EQUAL_INT(CONFIG_BOA, desmontarConfig(mem.dado[0], mem.tamanho[0], c, o, im));
  TEST_ASSERT_EQUAL_STRING(senha, c.senha);
}
static void maisNova(int i) {
  mem.tamanho[i] = montarConfig(mem.dado[i], 1024, fabrica, 50, 1);
  mem.dado[i][4] = CONFIG_VERSAO + 1;
  escrever32(mem.dado[i] + mem.tamanho[i] - 4, crc32(mem.dado[i], mem.tamanho[i] - 4));
}

void setUp() { mem.zerar(); preencher(fabrica, "senha-antiga"); }
void tearDown() {}

// ---- caminho feliz ----
void primeira_vez_importa_e_grava_duas_copias() {
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PRIMEIRA_VEZ, r.origem);
  TEST_ASSERT_EQUAL_INT(0, r.avisos);
  TEST_ASSERT_EQUAL_MEMORY(&fabrica, &r.config, sizeof(Config));
  copiasIguaisEBoas("senha-antiga");
}
void reiniciar_le_da_placa_sem_gravar() {
  ligar();
  for (int i = 0; i < 50; i++) {
    ligar();
    TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
    TEST_ASSERT_EQUAL_INT(0, r.avisos);
    TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
    TEST_ASSERT_EQUAL_MEMORY(&fabrica, &r.config, sizeof(Config));
  }
}
void secrets_mudado_e_importado_uma_vez() {
  ligar();
  preencher(fabrica, "senha-trocada");
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_REIMPORTADA, r.origem);
  emUso("senha-trocada");
  copiasIguaisEBoas("senha-trocada");
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
// O que o cadastro pelo navegador vai fazer na fase 10: a configuracao salva
// difere do secrets.h, mas o secrets.h nao mudou.
void editada_na_placa_nao_e_desfeita_pelo_mesmo_firmware() {
  ligar();
  Config editada = r.config;
  strcpy(editada.maquinas[0].nome, "renomeada");
  const uint32_t im = impressaoDaConfig(fabrica);
  for (int i = 0; i < 2; i++) mem.tamanho[i] = montarConfig(mem.dado[i], 1024, editada, 9, im);
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_STRING("renomeada", r.config.maquinas[0].nome);
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}

// ---- vinda da fase 1 ----
static void gravarComoFase1(const Config& cfg, const Config& importada) {
  for (int i = 0; i < 2; i++) mem.tamanho[i] = montarConfig(mem.dado[i], 1024, cfg, 4, impressaoDaConfig(importada, 1), 1);
}
void configuracao_da_fase_1_e_convertida() {
  gravarComoFase1(fabrica, fabrica);
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_INT(0, r.avisos);
  TEST_ASSERT_EQUAL_MEMORY(&fabrica, &r.config, sizeof(Config));
  TEST_ASSERT_EQUAL_INT(2, mem.dado[0][4]);
  copiasIguaisEBoas("senha-antiga");
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void conversao_nao_perde_o_que_foi_editado_na_placa() {
  Config editada = fabrica; strcpy(editada.maquinas[0].nome, "renomeada");
  gravarComoFase1(editada, fabrica);
  ligar(); TEST_ASSERT_EQUAL_STRING("renomeada", r.config.maquinas[0].nome);
  ligar(); TEST_ASSERT_EQUAL_STRING("renomeada", r.config.maquinas[0].nome);
  TEST_ASSERT_EQUAL_INT(0, r.avisos);
}
void intervalo_novo_no_secrets_vale_ja_na_conversao() {
  gravarComoFase1(fabrica, fabrica);
  fabrica.maquinas[0].intervaloSegundos = 60;
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_REIMPORTADA, r.origem);
  TEST_ASSERT_EQUAL_UINT16(60, r.config.maquinas[0].intervaloSegundos);
}
void luz_acaba_durante_a_conversao() {
  for (int corte = 0; corte <= 2 * bytesDaConfig(1); corte++) {
    mem.zerar(); gravarComoFase1(fabrica, fabrica);
    mem.cortarEm = corte; carregarConfig(mem, fabrica, r);
    ligar(); emUso("senha-antiga"); copiasIguaisEBoas("senha-antiga");
    TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  }
}
// LIM-06: passou da cota, nada muda.
void secrets_acima_da_cota_mantem_a_salva() {
  ligar();
  uint8_t antes[2][1024]; memcpy(antes, mem.dado, sizeof(antes));
  fabrica.maquinas[1] = fabrica.maquinas[0]; fabrica.total = 2;
  strcpy(fabrica.maquinas[1].nome, "outra"); fabrica.maquinas[1].ip[3]++; fabrica.maquinas[1].mac[5]++;
  fabrica.maquinas[0].intervaloSegundos = 10;
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_INT(CFG_COTA, r.erro);
  TEST_ASSERT_EQUAL_INT(1, r.config.total);
  TEST_ASSERT_EQUAL_MEMORY(antes, mem.dado, sizeof(antes));
}

// ---- estrago ----
void uma_copia_estragada_e_refeita() {
  for (int i = 0; i < 2; i++) {
    mem.zerar(); ligar();
    mem.dado[i][40] ^= 1;
    ligar();
    TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
    TEST_ASSERT_EQUAL_INT(AVISO_COPIA_ESTRAGADA, r.avisos);
    TEST_ASSERT_EQUAL_INT(1, mem.gravacoes);
    copiasIguaisEBoas("senha-antiga");
    ligar();
    TEST_ASSERT_EQUAL_INT(0, r.avisos);
  }
}
void copia_que_sumiu_ou_nao_le_e_refeita() {
  ligar(); mem.tamanho[1] = 0;
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_INT(0, r.avisos);   // faltar nao e estrago: a luz pode ter acabado
  copiasIguaisEBoas("senha-antiga");
  mem.falhaAoLer[0] = true;
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  emUso("senha-antiga");
  TEST_ASSERT_TRUE(r.avisos & AVISO_COPIA_ESTRAGADA);
}
void as_duas_estragadas_a_placa_segue_com_a_compilada() {
  ligar();
  mem.dado[0][40] ^= 1; mem.dado[1][60] ^= 1;
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_COMPILADA, r.origem);
  TEST_ASSERT_TRUE(r.avisos & AVISO_TUDO_ESTRAGADO);
  emUso("senha-antiga");
  copiasIguaisEBoas("senha-antiga");
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
}
void copias_diferentes_vale_a_mais_recente() {
  ligar();
  const uint32_t im = impressaoDaConfig(fabrica);
  Config nova = fabrica; strcpy(nova.senha, "senha-recente");
  mem.tamanho[1] = montarConfig(mem.dado[1], 1024, nova, 2, im);
  ligar(); emUso("senha-recente"); copiasIguaisEBoas("senha-recente");
}
// Depois de 4 bilhoes de gravacoes a ordem volta a zero; um atacante chega la
// numa so.
void ordem_dando_a_volta_continua_certa() {
  const uint32_t im = impressaoDaConfig(fabrica);
  Config nova = fabrica; strcpy(nova.senha, "senha-recente");
  mem.tamanho[0] = montarConfig(mem.dado[0], 1024, fabrica, 0xFFFFFFFFu, im);
  mem.tamanho[1] = montarConfig(mem.dado[1], 1024, nova, 0, im);
  ligar(); emUso("senha-recente");
  preencher(fabrica, "mais-uma-senha");
  ligar(); emUso("mais-uma-senha"); ligar(); emUso("mais-uma-senha");
}

// ---- falta de luz e memoria ruim ----
void luz_acaba_em_qualquer_byte_e_nada_se_perde() {
  const int n = bytesDaConfig(1);
  for (int corte = 0; corte <= 2 * n; corte++) {
    mem.zerar(); preencher(fabrica, "senha-antiga"); ligar();
    preencher(fabrica, "senha-trocada");
    mem.cortarEm = corte;
    carregarConfig(mem, fabrica, r);          // a luz acaba aqui no meio
    // Olha o que ficou na flash: sempre sobra ao menos uma copia inteira.
    Config c; uint32_t o, im; int boas = 0;
    for (int i = 0; i < 2; i++) boas += desmontarConfig(mem.dado[i], mem.tamanho[i], c, o, im) == CONFIG_BOA;
    TEST_ASSERT_TRUE_MESSAGE(boas >= 1, "ficou sem nenhuma copia boa");
    ligar();                                  // a luz volta
    emUso("senha-trocada");
    copiasIguaisEBoas("senha-trocada");
  }
}
// O pior caso: uma copia ja estava estragada quando a luz acaba. A unica boa
// nao pode ser a primeira a ser regravada.
void luz_acaba_com_uma_copia_ja_estragada() {
  for (int ruim = 0; ruim < 2; ruim++) {
    for (int corte = 0; corte < bytesDaConfig(1); corte++) {
      mem.zerar(); preencher(fabrica, "senha-antiga"); ligar();
      mem.dado[ruim][40] ^= 1;
      preencher(fabrica, "senha-trocada");
      mem.cortarEm = corte;
      carregarConfig(mem, fabrica, r);
      Config c; uint32_t o, im;
      TEST_ASSERT_EQUAL_INT(CONFIG_BOA, desmontarConfig(mem.dado[1 - ruim], mem.tamanho[1 - ruim], c, o, im));
      TEST_ASSERT_EQUAL_STRING("senha-antiga", c.senha);
    }
  }
}
void luz_acaba_na_primeira_vez() {
  for (int corte = 0; corte <= 2 * bytesDaConfig(1); corte++) {
    mem.zerar(); mem.cortarEm = corte;
    carregarConfig(mem, fabrica, r);
    ligar(); emUso("senha-antiga"); copiasIguaisEBoas("senha-antiga");
  }
}
void memoria_que_nao_abre_nao_para_a_vigia() {
  mem.naoAbre = true; ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_COMPILADA, r.origem);
  TEST_ASSERT_EQUAL_INT(AVISO_SEM_MEMORIA, r.avisos);
  emUso("senha-antiga");
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void memoria_cheia_ou_mentirosa_avisa_e_segue() {
  mem.cheia = true; ligar();
  TEST_ASSERT_TRUE(r.avisos & AVISO_NAO_GRAVOU); emUso("senha-antiga");
  mem.zerar(); mem.mente = true; ligar();
  TEST_ASSERT_TRUE(r.avisos & AVISO_NAO_GRAVOU); emUso("senha-antiga");
}
void gravacao_que_falha_nao_estraga_a_copia_boa() {
  ligar(); preencher(fabrica, "senha-trocada");
  mem.mente = true; ligar();
  TEST_ASSERT_EQUAL_INT(1, mem.gravacoes);     // parou na primeira
  emUso("senha-trocada");
  TEST_ASSERT_TRUE(r.avisos & AVISO_NAO_GRAVOU);
  copiasIguaisEBoas("senha-antiga");
}

// ---- versao mais nova e secrets.h ruim ----
void firmware_antigo_nao_apaga_configuracao_mais_nova() {
  for (int caso = 0; caso < 3; caso++) {       // 0: copia 0; 1: copia 1; 2: as duas
    mem.zerar(); ligar();
    if (caso != 1) maisNova(0);
    if (caso != 0) maisNova(1);
    uint8_t antes[2][1024]; memcpy(antes, mem.dado, sizeof(antes));
    preencher(fabrica, "senha-trocada");
    ligar();
    TEST_ASSERT_TRUE(r.avisos & AVISO_MAIS_NOVA);
    TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
    TEST_ASSERT_EQUAL_MEMORY(antes, mem.dado, sizeof(antes));
    emUso("senha-trocada");
    preencher(fabrica, "senha-antiga");
  }
}
void mais_nova_junto_de_estragada_tambem_nao_e_apagada() {
  ligar(); maisNova(0); mem.dado[1][40] ^= 1;
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_COMPILADA, r.origem);
  TEST_ASSERT_EQUAL_INT(AVISO_MAIS_NOVA | AVISO_TUDO_ESTRAGADO, r.avisos);
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void doze_maquinas_sobrevivem_e_se_refazem() {
  fabrica.total = 12;
  for (int i = 1; i < 12; i++) {
    fabrica.maquinas[i] = fabrica.maquinas[0];
    snprintf(fabrica.maquinas[i].nome, sizeof(fabrica.maquinas[i].nome), "maquina-%d", i);
    fabrica.maquinas[i].ip[3]  = (uint8_t)(100 + i);
    fabrica.maquinas[i].mac[5] = (uint8_t)(1 + i);
  }
  ligar(); mem.dado[0][480] ^= 1; ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_EQUAL_MEMORY(&fabrica, &r.config, sizeof(Config));
  copiasIguaisEBoas("senha-antiga");
}
// Este firmware vigia uma maquina. Doze salvas so podem ter vindo de um
// firmware posterior ou de quem escreveu na flash: nao usa e nao apaga.
void mais_maquinas_do_que_o_firmware_vigia_nao_sao_usadas() {
  Config doze = fabrica;
  doze.total = 12;
  for (int i = 1; i < 12; i++) {
    doze.maquinas[i] = doze.maquinas[0];
    snprintf(doze.maquinas[i].nome, sizeof(doze.maquinas[i].nome), "maquina-%d", i);
    doze.maquinas[i].ip[3]  = (uint8_t)(100 + i);
    doze.maquinas[i].mac[5] = (uint8_t)(1 + i);
  }
  const uint32_t im = impressaoDaConfig(fabrica);
  for (int i = 0; i < 2; i++) mem.tamanho[i] = montarConfig(mem.dado[i], 1024, doze, 9, im);
  carregarConfig(mem, fabrica, r, 1);
  TEST_ASSERT_EQUAL_INT(1, r.config.total);
  TEST_ASSERT_EQUAL_INT(ORIGEM_COMPILADA, r.origem);
  TEST_ASSERT_EQUAL_INT(AVISO_MAIS_NOVA, r.avisos);
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void configuracao_maior_que_o_buffer_conta_como_mais_nova() {
  ligar(); mem.tamanho[0] = mem.tamanho[1] = 1000;
  ligar();
  TEST_ASSERT_TRUE(r.avisos & AVISO_MAIS_NOVA);
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void secrets_novo_ruim_mantem_a_salva() {
  ligar(); preencher(fabrica, "curta");
  ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_PLACA, r.origem);
  TEST_ASSERT_TRUE(r.avisos & AVISO_SECRETS_RUIM);
  TEST_ASSERT_EQUAL_INT(CFG_SENHA, r.erro);
  emUso("senha-antiga");
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void secrets_ruim_sem_nada_salvo_usa_como_hoje() {
  preencher(fabrica, "curta"); ligar();
  TEST_ASSERT_EQUAL_INT(ORIGEM_COMPILADA, r.origem);
  TEST_ASSERT_TRUE(r.avisos & AVISO_SECRETS_RUIM);
  emUso("curta");
  TEST_ASSERT_EQUAL_INT(0, mem.gravacoes);
}
void impressao_muda_com_qualquer_campo() {
  const uint32_t base = impressaoDaConfig(fabrica);
  Config c = fabrica; c.maquinas[0].bootSegundos++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.maquinas[0].mac[5]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.mascara[2] = 0;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.ssid[0]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.senha[0]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.ip[3]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.gateway[3]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.maquinas[0].nome[0]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.maquinas[0].ip[3]++;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
  c = fabrica; c.total = 2;
  TEST_ASSERT_NOT_EQUAL(base, impressaoDaConfig(c));
}
// D-12: a senha nao pode chegar a tela nenhuma.
void nenhum_texto_mostra_a_senha() {
  strcpy(fabrica.senha, "SENHA-CANARIO");
  char t[160];
  for (int o = ORIGEM_PLACA; o <= ORIGEM_COMPILADA; o++) {
    TEST_ASSERT_NULL(strstr(textoOrigem((OrigemConfig)o), "CANARIO"));
  }
  for (int a = 1; a <= AVISO_SECRETS_RUIM; a <<= 1) {
    r.avisos = a; r.erro = CFG_SENHA; r.config = fabrica;
    textoAviso(t, sizeof(t), r, a);
    TEST_ASSERT_TRUE(strlen(t) > 0 && strlen(t) <= 55);   // cabe no historico
    TEST_ASSERT_NULL(strstr(t, "CANARIO"));
  }
  for (int e = CFG_OK; e <= CFG_COTA; e++) {
    r.erro = (ErroConfig)e;
    textoAviso(t, sizeof(t), r, AVISO_SECRETS_RUIM);
    TEST_ASSERT_TRUE_MESSAGE(strlen(t) <= 55, t);
  }
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(primeira_vez_importa_e_grava_duas_copias);
  RUN_TEST(reiniciar_le_da_placa_sem_gravar);
  RUN_TEST(secrets_mudado_e_importado_uma_vez);
  RUN_TEST(editada_na_placa_nao_e_desfeita_pelo_mesmo_firmware);
  RUN_TEST(configuracao_da_fase_1_e_convertida);
  RUN_TEST(conversao_nao_perde_o_que_foi_editado_na_placa);
  RUN_TEST(intervalo_novo_no_secrets_vale_ja_na_conversao);
  RUN_TEST(luz_acaba_durante_a_conversao);
  RUN_TEST(secrets_acima_da_cota_mantem_a_salva);
  RUN_TEST(uma_copia_estragada_e_refeita);
  RUN_TEST(copia_que_sumiu_ou_nao_le_e_refeita);
  RUN_TEST(as_duas_estragadas_a_placa_segue_com_a_compilada);
  RUN_TEST(copias_diferentes_vale_a_mais_recente);
  RUN_TEST(ordem_dando_a_volta_continua_certa);
  RUN_TEST(luz_acaba_em_qualquer_byte_e_nada_se_perde);
  RUN_TEST(luz_acaba_com_uma_copia_ja_estragada);
  RUN_TEST(luz_acaba_na_primeira_vez);
  RUN_TEST(memoria_que_nao_abre_nao_para_a_vigia);
  RUN_TEST(memoria_cheia_ou_mentirosa_avisa_e_segue);
  RUN_TEST(gravacao_que_falha_nao_estraga_a_copia_boa);
  RUN_TEST(firmware_antigo_nao_apaga_configuracao_mais_nova);
  RUN_TEST(mais_nova_junto_de_estragada_tambem_nao_e_apagada);
  RUN_TEST(doze_maquinas_sobrevivem_e_se_refazem);
  RUN_TEST(mais_maquinas_do_que_o_firmware_vigia_nao_sao_usadas);
  RUN_TEST(configuracao_maior_que_o_buffer_conta_como_mais_nova);
  RUN_TEST(secrets_novo_ruim_mantem_a_salva);
  RUN_TEST(secrets_ruim_sem_nada_salvo_usa_como_hoje);
  RUN_TEST(impressao_muda_com_qualquer_campo);
  RUN_TEST(nenhum_texto_mostra_a_senha);
  return UNITY_END();
}
