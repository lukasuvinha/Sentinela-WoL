/*
  ESP32 - Sentinela Wake-on-LAN
  -----------------------------
  Compilado e gravado via PlatformIO no VS Code / VSCodium.

  Funcao do dispositivo: manter uma maquina da rede ligada.

  Fluxo continuo:
    ONLINE   -> pinga o alvo a cada 5 min. Enquanto responder, so observa.
    OFFLINE  -> nao respondeu: envia magic packet, espera o boot, pinga de novo.
                Se ainda nao subiu, repete indefinidamente ate ligar.
                Quando ligar, volta para ONLINE.

  Por que ping por IP e nao por MAC: ICMP e camada 3 e exige um endereco IP;
  nao existe "pingar um MAC". O equivalente em camada 2 seria ARP, mas ARP e
  uma consulta indexada por IP (continua precisando do IP) e, pior, algumas
  NICs armadas para Wake-on-LAN respondem ARP com a maquina desligada -
  reportariam "ligado" para um servidor morto. ICMP exige a pilha de rede do
  SO no ar, que e exatamente a condicao que queremos detectar.
*/

#include <Arduino.h>
#include <WiFi.h>
#include <WiFiUdp.h>
#include <WebServer.h>   // vem no core do ESP32; nao exige lib_deps
#include "secrets.h"     // credenciais reais - fica fora do git
#include "historico.h"   // historico de ocorrencias; testado no PC
#include "html.h"        // nome de maquina nao vira codigo na pagina
#include "configuracao_nvs.h"   // configuracao salva na placa; testada no PC

// ---- Migracao do formato do secrets.h (1.x -> 2.x) -------------------
// Estas diretivas existem para que um secrets.h no formato antigo produza
// UMA linha dizendo o que fazer, em vez de uma cascata de erros sobre
// simbolos que nao existem mais.
//
// Sao excludentes de proposito: um secrets.h 1.x tambem nao tem
// SECRET_ALVOS, e reclamar das duas coisas so afoga a mensagem util.
#if defined(SECRET_ALVO_MAC)
#error "secrets.h esta no formato 1.x: troque SECRET_ALVO_NOME/MAC/IP pela lista SECRET_ALVOS. Veja a secao 'Migrar da 1.x' no README."
#define SECRETS_INUTILIZAVEL
#elif !defined(SECRET_ALVOS)
#error "SECRET_ALVOS nao esta definido: copie src/secrets.example.h para src/secrets.h e preencha. Veja a secao 'Configuracao' no README."
#define SECRETS_INUTILIZAVEL
#endif

#ifdef SECRETS_INUTILIZAVEL
// O #error acima JA FALHOU o build - esta lista nunca vira firmware.
//
// Ela existe por um motivo so: sem uma SECRET_ALVOS qualquer, o
// compilador despeja mais uma duzia de erros sobre simbolos que nao
// existem, e a linha que diz o que fazer fica enterrada no meio deles.
// Os valores sao escolhidos para passar por todas as travas, para que
// nem elas gerem ruido.
#undef SECRET_ALVOS
#define SECRET_ALVOS { { "migre-o-secrets", Ipv4(10, 0, 0, 1), Mac(0x02, 0, 0, 0, 0, 1), 90 }, }
#endif

// API de ping nativa do ESP-IDF. Ja vem no liblwip.a do core,
// nao precisa de biblioteca externa em lib_deps.
#include "lwip/ip_addr.h"
#include "ping/ping_sock.h"

// ======================== CONFIGURACAO ==========================
//
// Esta secao NAO e o lugar de editar para instalar o aparelho em outra
// rede. Tudo que e especifico da instalacao - credenciais de Wi-Fi,
// nome/IP/MAC do alvo, endereco do proprio ESP32 - vive em
// src/secrets.h, que fica fora do git. O que vem abaixo apenas CONSOME
// esses valores, dando a eles um tipo e um nome utilizavel no resto do
// arquivo.
//
// O que de fato mora aqui, e nao no secrets.h, sao os parametros de
// COMPORTAMENTO: tempos, numero de repeticoes, tetos. Esses sao decisao
// do projeto e nao dado de quem instalou - valem igual em qualquer rede,
// e mudar um deles muda o que a sentinela faz, nao onde ela olha.
//
// Regra pratica para quem for mexer: se o valor muda de casa para casa,
// o lugar dele e o secrets.h. Se ele descreve como a sentinela se
// comporta, o lugar e aqui.
// ================================================================

// --- Identificacao do firmware ---
// EDITADA A MAO a cada versao significativa. Nao ha nada automatico
// atras disso: nem tag de git, nem numero de build. E deliberado - o
// aparelho e gravado por USB, de um clone que pode estar em qualquer
// ponto do historico, e um numero gerado automaticamente daria a
// impressao de rastreabilidade que nao existe. Este numero diz "que
// versao eu quis gravar"; o __DATE__/__TIME__ do banner diz "quando este
// binario foi feito", que e o dado objetivo.
const char* FIRMWARE_VERSAO = "1.0";

// --- Wi-Fi ---
// Credenciais vem de src/secrets.h (arquivo no .gitignore).
// Copie src/secrets.example.h se ainda nao existir.
// A rede precisa ser 2.4 GHz - o ESP32 nao fala 5 GHz.
//
// SSID, senha, enderecos e maquinas do secrets.h sao so o ponto de partida: a
// placa importa e passa a usar a copia salva nela. Ver carregarConfiguracao().
// Quem precisar de um desses valores le de carga.config, nunca do SECRET_*.

// --- Alvo ---
// ---- As maquinas vigiadas ------------------------------------------
// Vem do secrets.h como UMA lista, e nao mais como tres campos soltos:
// sao dados da rede de quem instalou, nao do projeto.
//
// Ipv4 e Mac sao structs com construtor que EXIGE 4 e 6 argumentos, e nao
// vetores comuns. A diferenca decide um defeito silencioso: vetor comum
// aceita { 192, 0, 2 } e preenche o que falta com ZERO, entao o alvo
// viraria 192.0.2.0 sem uma unica mensagem, e a sentinela passaria a
// pingar um endereco que nao existe. Com construtor, faltar um argumento
// e erro de compilacao, com o numero da linha.
//
// E este nao e um risco teorico: o projeto ja perdeu tempo com um MAC de
// exemplo esquecido no firmware - ver o EPISODIO REGISTRADO abaixo.
//
// Guardam int, e nao uint8_t, tambem de proposito. Com uint8_t o 256
// chegaria aqui ja truncado para 0, e a trava de faixa nao teria o que
// reclamar: ela veria um zero legitimo. Guardando int, o valor chega
// inteiro e a mensagem pode dizer qual octeto esta fora. A conversao para
// uint8_t acontece no uso, nao no armazenamento.
struct Ipv4 {
  int o[4];
  constexpr Ipv4(int a, int b, int c, int d) : o{a, b, c, d} {}
};

struct Mac {
  int b[6];
  constexpr Mac(int b0, int b1, int b2, int b3, int b4, int b5)
      : b{b0, b1, b2, b3, b4, b5} {}
};

// Uma maquina vigiada: como chamar, onde pingar, para onde mandar o magic
// packet, e quanto tempo ela costuma levar para subir.
//
// O tempo de boot era uma constante global na v1.0 (ESPERA_POS_WOL_MS).
// Virou coluna da lista porque e caracteristica da MAQUINA e nao do
// projeto: um NAS sobe em 40 s e um servidor grande leva tres minutos.
struct Alvo {
  const char* nome;
  Ipv4        ip;
  Mac         mac;    // da interface CABEADA do alvo, nao do ESP32
  int         bootSegundos;
};

// Tetos de PROJETO, nao de instalacao - por isso vivem aqui e nao no
// secrets.h.
//
// O teto de 12 nao e limite de memoria: cem maquinas caberiam em poucos
// KB. E limite de TEMPO. No pior caso, com todas desligadas, cada
// verificacao custa ~3,6 s de ping, e o compromisso do projeto e olhar
// cada maquina a cada 5 min. Doze deixam folga larga; o numero volta a
// ser discutido quando o escalonador existir.
constexpr int TETO_DE_ALVOS = MAQUINAS_MAX;   // 12, em configuracao.h

// Faixa aceitavel para o tempo de boot declarado de cada maquina.
// Abaixo de 10 s nao existe maquina que suba; acima de 600 s o mais
// provavel e que alguem tenha escrito milissegundos no campo de segundos.
constexpr int BOOT_MIN_S = 10;
constexpr int BOOT_MAX_S = 600;

constexpr Alvo ALVOS[] = SECRET_ALVOS;
constexpr int  N_ALVOS = sizeof(ALVOS) / sizeof(ALVOS[0]);

// EPISODIO REGISTRADO - nao ha codigo para reativar aqui.
//
// O projeto nasceu de um template de Wake-on-LAN que trazia o MAC de
// exemplo 00:1A:2B:3C:4D:5E embutido no firmware. Esse valor ficou no
// lugar do MAC real por engano, e a sentinela passou um tempo mandando
// magic packet para um endereco que nao existe na rede: o pacote saia
// perfeito, nada acontecia, e nao havia erro nenhum em lugar nenhum.
//
// Fica anotado porque o sintoma - WoL "funcionando" e alvo que nunca
// acorda - e dos mais dificeis de diagnosticar do zero. E foi esse
// episodio que motivou as travas de compilacao da lista, mais abaixo:
// hoje um MAC de exemplo esquecido nao chega a virar firmware.

// --- Endereco do proprio ESP32 ---
// IP fixo para que a pagina de status tenha um endereco estavel. Com DHCP
// o IP muda sem aviso e a pagina "some" justamente quando alguem precisa
// dela. Ver o bloco em garantirWiFi() sobre como voltar a DHCP.
// O endereco em uso esta em carga.config, com o do roteador e a mascara.

// Broadcast "limitado": nao depende da faixa de IP da rede,
// entao trocar de roteador/provedor nao exige mexer aqui.
IPAddress BROADCAST_IP(255, 255, 255, 255);

const int WOL_PORT   = 9;   // porta padrao do Wake-on-LAN
const int REPETICOES = 3;   // manda o pacote 3x (UDP nao garante entrega)

// --- Tempos ---
// Quanto insistir no Wi-Fi antes de desistir e reiniciar.
//
// Eram 30 s, e a medicao mostrou que era pouco. Em dois episodios
// capturados o roteador entrou num estado em que nenhum aparelho
// conseguia associar - o PC da bancada ficou 66 s fora numa das medicoes,
// e o AP levou minutos para voltar. Com 30 s de timeout mais 10 s de
// espera, cada volta custava ~40 s, e uma unica indisponibilidade do
// roteador produzia varios reinicios seguidos.
//
// Reiniciar nao ajuda quando quem esta fora e o AP: so troca uma espera
// por outra, e ainda apaga o historico que vive na RAM. O reinicio existe
// para o caso do stack de Wi-Fi DESTE aparelho travar, que e raro - e 3
// min continuam curtos o bastante para cobrir esse caso.
const unsigned long WIFI_TIMEOUT_MS = 3UL * 60UL * 1000UL;  // 3 min

// Espera entre anunciar a falha e reiniciar. Constante, e nao numero solto
// no meio da frase: a mensagem de serial e montada a partir dela, porque
// este projeto ja foi mordido por valor escrito a mao (ver o "24h" do
// reinicio periodico).
const unsigned long ESPERA_ANTES_DE_REINICIAR_MS = 10UL * 1000UL;  // 10 s

const unsigned long INTERVALO_MONITORAMENTO_MS = 5UL * 60UL * 1000UL;  // 5 min
const unsigned long INTERVALO_RETENTATIVA_MS   = 5UL * 60UL * 1000UL;  // 5 min

// O tempo de boot NAO e constante global: e o quarto campo de cada entrada
// de SECRET_ALVOS, porque e caracteristica da maquina e nao do projeto. Um
// NAS sobe em 40 s e um servidor grande leva tres minutos.

// Pausa de cada passagem do laco principal. Curta de proposito: e ela que
// define de quanto em quanto tempo a pagina e atendida e o relogio das
// maquinas e consultado. Baixar muito so gasta CPU sem ganhar nada;
// subir atrasa a resposta da pagina na mesma medida.
const unsigned long PAUSA_DO_LACO_MS = 50;

// Defasagem entre as maquinas no PRIMEIRO ciclo: a maquina i estreia
// agendada para agora + i * este valor. Com uma maquina so nao muda nada
// (i = 0), e esta escrito agora porque a etapa 3 precisa: sem defasagem,
// N maquinas fariam a primeira verificacao todas no mesmo instante, e
// como cada ping bloqueia por ate ~4,5 s, a ultima da fila so seria
// atendida N vezes esse tempo depois - com a pagina presa junto.
const unsigned long ESCALONAMENTO_INICIAL_MS = 3UL * 1000UL;  // 3 s

// Quantas tentativas rapidas antes de espacar as retentativas. Evita
// martelar a rede quando o alvo esta fisicamente desligado da tomada,
// sem nunca desistir (o requisito e insistir ate ligar).
const int TENTATIVAS_RAPIDAS = 3;

// Reinicio periodico de higiene. Ver o bloco no inicio do loop().
const unsigned long REINICIO_PERIODICO_MS = 24UL * 60UL * 60UL * 1000UL;  // 24 h

// O teste no loop() e "millis() > REINICIO_PERIODICO_MS", comparacao
// direta. Ela so e valida porque a referencia e o boot, onde millis()
// vale 0, e porque 24 h esta muito longe do estouro de ~49,7 dias do
// unsigned long de 32 bits. Passado o estouro, millis() volta a zero e a
// comparacao direta deixa de significar "ja se passaram N ms".
//
// O teto de 40 dias abaixo existe para que aumentar a constante nao
// quebre isso em silencio: quem subir o valor alem dele para com erro de
// compilacao, e nao com um aparelho que reinicia na hora errada meses
// depois. Ver a ressalva no comentario de esperar().
static_assert(REINICIO_PERIODICO_MS < 40UL * 24UL * 60UL * 60UL * 1000UL,
              "REINICIO_PERIODICO_MS perto demais do estouro de millis() (~49,7 dias). "
              "Acima de ~40 dias a comparacao direta do loop() deixa de valer: "
              "troque por (millis() - referencia) > REINICIO_PERIODICO_MS, "
              "guardando a referencia do boot numa variavel.");

// --- Ping ---
const uint32_t PINGS_POR_CHECAGEM = 3;      // considera online com 1 resposta
const uint32_t PING_TIMEOUT_MS    = 1000;
const uint32_t PING_INTERVALO_MS  = 500;

// ================================================================

// Trava de compilacao: impede gravar um firmware sem credenciais uteis.
// Sem isso o erro so apareceria como uma falha de conexao silenciosa na
// serial, depois de a placa ja estar gravada.
//
// Sao duas checagens por campo, porque cada uma pega um descuido diferente:
//   - mesmaString: copiou o secrets.example.h e esqueceu de editar
//   - vazia:       apagou o valor e deixou "" (a string vazia passava
//                  pela checagem de placeholder, entao o build seguia
//                  e gerava firmware com SSID e senha em branco)
static bool constexpr mesmaString(const char* a, const char* b) {
  return *a == *b && (*a == '\0' || mesmaString(a + 1, b + 1));
}
static bool constexpr vazia(const char* s) {
  return *s == '\0';
}
static constexpr int comprimento(const char* s) {
  return *s == '\0' ? 0 : 1 + comprimento(s + 1);
}

static_assert(!mesmaString(SECRET_WIFI_SSID, "PREENCHER_SSID_AQUI"),
              "Preencha SECRET_WIFI_SSID em src/secrets.h antes de compilar.");
static_assert(!vazia(SECRET_WIFI_SSID),
              "SECRET_WIFI_SSID esta vazio em src/secrets.h. Nao existe rede sem nome.");
static_assert(comprimento(SECRET_WIFI_SSID) <= 32,
              "SECRET_WIFI_SSID passa de 32 caracteres em src/secrets.h. Nenhuma rede Wi-Fi tem nome maior.");

static_assert(!mesmaString(SECRET_WIFI_PASSWORD, "PREENCHER_SENHA_AQUI"),
              "Preencha SECRET_WIFI_PASSWORD em src/secrets.h antes de compilar.");
// Rede aberta (sem senha) e o unico caso legitimo de senha vazia. Se for
// esse o seu caso, comente o static_assert abaixo - mas note que uma rede
// aberta e escolha ruim para um aparelho que fica ligado permanentemente.
static_assert(!vazia(SECRET_WIFI_PASSWORD),
              "SECRET_WIFI_PASSWORD esta vazia em src/secrets.h. Veja o comentario acima se a rede for aberta.");
static_assert(comprimento(SECRET_WIFI_PASSWORD) <= 64,
              "SECRET_WIFI_PASSWORD passa de 64 caracteres em src/secrets.h. O Wi-Fi nao aceita senha maior.");

// As mesmas regras de validarConfig(), aqui na compilacao. Sem elas um
// secrets.h errado viraria firmware, a placa o recusaria e seguiria com a
// configuracao antiga, e o aviso so apareceria depois de gravar.
constexpr bool soHexadecimal(const char* s) {
  return *s == '\0' || (((*s >= '0' && *s <= '9') || (*s >= 'a' && *s <= 'f')
                         || (*s >= 'A' && *s <= 'F')) && soHexadecimal(s + 1));
}
// Vazia (rede aberta) passa: quem cobra senha e a trava de cima.
static_assert(vazia(SECRET_WIFI_PASSWORD) || comprimento(SECRET_WIFI_PASSWORD) >= 8,
              "SECRET_WIFI_PASSWORD tem menos de 8 caracteres em src/secrets.h. O Wi-Fi nao aceita senha menor.");
static_assert(comprimento(SECRET_WIFI_PASSWORD) != 64 || soHexadecimal(SECRET_WIFI_PASSWORD),
              "SECRET_WIFI_PASSWORD com 64 caracteres so pode ser a chave em hexadecimal. Senha comum vai ate 63.");


// ---- Teto do nome, e a conta que o produz ----------------------------
// O nome desemboca no buffer mais apertado do projeto: cada entrada do
// historico e um char[HISTORICO_TEXTO], e o snprintf que a preenche trunca
// em SILENCIO - no canal que existe justamente para contar o que
// aconteceu. Sem trava, um nome comprido comeria o fim da mensagem sem
// nenhum aviso.
//
// A CONTA, refeita a partir dos tres formatos que usam ALVO_NOME.
// Uteis = HISTORICO_TEXTO - 1 = 55 (o snprintf reserva o terminador).
//
//   formato                                 literal  teto do nome
//   "%s parou de responder"                      19        36
//   "%s ONLINE (ja estava ligado no boot)"       34        21
//   "%s ONLINE apos %d tentativa(s) de WoL"      33   21 - digitos
//
// O terceiro manda, porque o %d cresce. Dimensionado para 4 digitos:
// 55 - 33 - 4 = 18. Quatro digitos sao 9999 tentativas, e como as
// retentativas ficam espacadas de 5 min depois das tres primeiras, isso e
// mais de um mes de alvo fora do ar - a essa altura o problema nao e o
// texto da ocorrencia.
//
// E se estourar mesmo assim, o dano e limitado: o %s vem PRIMEIRO no
// formato, entao o nome nunca e a parte cortada - quem perde o fim e a
// mensagem ("... de WoL" vira "... de W").
//
// QUEM MEXER NO TEXTO DAS OCORRENCIAS PRECISA REFAZER ESTA CONTA. Se o
// maior literal crescer, o teto abaixo tem que encolher na mesma medida.
constexpr int ALVO_NOME_MAX = 18;
static_assert(sizeof(Maquina::nome) == ALVO_NOME_MAX + 1,
              "O nome em configuracao.h e o ALVO_NOME_MAX precisam andar juntos.");


// Espelho de HISTORICO_TEXTO, que so e declarado mais adiante no arquivo.
// O static_assert la embaixo garante que os dois nao se separem: mudar o
// tamanho do historico sem refazer a conta acima para o build.
constexpr int HISTORICO_TEXTO_ESPELHO = 56;


// Quantos digitos do contador de tentativas cabem no orcamento. Quatro
// digitos sao 9999 tentativas; com retentativas de 5 min depois das tres
// primeiras, mais de um mes de alvo fora do ar.
constexpr int DIGITOS_RESERVADOS = 4;

// ---- Os formatos das ocorrencias que usam o nome ---------------------
// Extraidos para constantes NOMEADAS por um motivo unico: assim a trava
// logo abaixo consegue MEDI-LOS. Enquanto eram literais soltos dentro do
// registrar(), a conta do teto do nome vivia num comentario - e comentario
// nao compila.
//
// Estes tres textos aparecem na pagina de status. Mexer neles e legitimo;
// mexer sem refazer a conta, nao. A partir daqui o compilador cobra.
constexpr char FMT_ALVO_SUBIU[]      = "%s ONLINE apos %d tentativa(s) de WoL";
constexpr char FMT_ALVO_JA_ESTAVA[]  = "%s ONLINE (ja estava ligado no boot)";
constexpr char FMT_ALVO_SEM_RESPOSTA[] = "%s parou de responder";

// Pior caso de uma ocorrencia: o literal do formato (tirando os
// especificadores), mais o nome no teto, mais os digitos reservados.
// O -1 do comprimento tira o terminador que o sizeof do array inclui.
constexpr int piorCasoOcorrencia(const char* fmt, int digitos) {
  return comprimento(fmt) - 2                    /* o "%s" do nome */
                          - (digitos > 0 ? 2 : 0) /* o "%d", se houver */
                          + ALVO_NOME_MAX
                          + digitos;
}

// ---- A trava que o comentario pedia e nao conseguia garantir ---------
// Acrescentar meia duzia de palavras a qualquer uma das tres mensagens
// acima encolhia o espaco do nome EM SILENCIO. Agora para o build.
//
// E esta e a razao de ela existir, e nao "nome comprido": os nomes reais
// do parque tem 10 caracteres ou menos, entao ha 8 de folga sobrando. Essa
// folga nao corre risco por causa de um nome novo - corre risco porque
// alguem vai querer deixar uma mensagem mais clara, o que e exatamente o
// tipo de mudanca que este projeto faz toda semana. Foi assim com o "24h"
// e com o "10s".
static_assert(piorCasoOcorrencia(FMT_ALVO_SUBIU, DIGITOS_RESERVADOS)
                  <= HISTORICO_TEXTO_ESPELHO - 1,
              "O texto de '%s ONLINE apos %d tentativa(s) de WoL' cresceu e nao cabe "
              "mais no historico com um nome de ALVO_NOME_MAX caracteres. Encurte a "
              "mensagem, ou baixe o ALVO_NOME_MAX, ou aumente o HISTORICO_TEXTO.");
static_assert(piorCasoOcorrencia(FMT_ALVO_JA_ESTAVA, 0)
                  <= HISTORICO_TEXTO_ESPELHO - 1,
              "O texto de '%s ONLINE (ja estava ligado no boot)' cresceu e nao cabe "
              "mais no historico com um nome de ALVO_NOME_MAX caracteres. Encurte a "
              "mensagem, ou baixe o ALVO_NOME_MAX, ou aumente o HISTORICO_TEXTO.");
static_assert(piorCasoOcorrencia(FMT_ALVO_SEM_RESPOSTA, 0)
                  <= HISTORICO_TEXTO_ESPELHO - 1,
              "O texto de '%s parou de responder' cresceu e nao cabe mais no "
              "historico com um nome de ALVO_NOME_MAX caracteres. Encurte a "
              "mensagem, ou baixe o ALVO_NOME_MAX, ou aumente o HISTORICO_TEXTO.");


// ---- As travas da LISTA de alvos ------------------------------------
// MAC e IP sao os dois campos que mais precisam de trava: MAC errado nao
// gera erro nenhum em execucao (o magic packet sai perfeito para um
// endereco que nao existe) e IP errado faz a sentinela concluir que o
// alvo vive desligado. Este projeto ja foi vitima desse exato bug - ver o
// EPISODIO REGISTRADO la em cima.
//
// Na v1.0 o tamanho do MAC e do IP era conferido por sizeof do vetor do
// secrets.h. Agora nao precisa: os construtores de Ipv4 e Mac EXIGEM 4 e
// 6 argumentos, entao um IP com tres octetos nem chega a compilar - o
// erro vem do construtor, com o numero da linha. A trava de tamanho
// deixou de ser um static_assert e virou uma propriedade do tipo.
//
// Tudo abaixo e recursivo e de um unico return porque o build usa C++11,
// onde constexpr nao aceita corpo com declaracoes. Nao e estilo: e o que
// o padrao permite.

constexpr bool naFaixa(int v, int lo, int hi) { return v >= lo && v <= hi; }

constexpr bool ipNaFaixa(const Ipv4& p, int i) {
  return i == 4 || (naFaixa(p.o[i], 0, 255) && ipNaFaixa(p, i + 1));
}
constexpr bool macNaFaixa(const Mac& m, int i) {
  return i == 6 || (naFaixa(m.b[i], 0, 255) && macNaFaixa(m, i + 1));
}
constexpr bool mesmoIp(const Ipv4& a, const Ipv4& b, int i) {
  return i == 4 || (a.o[i] == b.o[i] && mesmoIp(a, b, i + 1));
}
constexpr bool mesmoMac(const Mac& a, const Mac& b, int i) {
  return i == 6 || (a.b[i] == b.b[i] && mesmoMac(a, b, i + 1));
}

// --- varreduras da lista inteira ---
constexpr bool algumNomePlaceholder(int i) {
  return i != N_ALVOS && (mesmaString(ALVOS[i].nome, "PREENCHER_NOME_DO_ALVO")
                          || algumNomePlaceholder(i + 1));
}
constexpr bool algumNomeVazio(int i) {
  return i != N_ALVOS && (vazia(ALVOS[i].nome) || algumNomeVazio(i + 1));
}
constexpr bool algumNomeComprido(int i) {
  return i != N_ALVOS && (comprimento(ALVOS[i].nome) > ALVO_NOME_MAX
                          || algumNomeComprido(i + 1));
}
constexpr bool algumIpForaDaFaixa(int i) {
  return i != N_ALVOS && (!ipNaFaixa(ALVOS[i].ip, 0) || algumIpForaDaFaixa(i + 1));
}
constexpr bool algumMacForaDaFaixa(int i) {
  return i != N_ALVOS && (!macNaFaixa(ALVOS[i].mac, 0) || algumMacForaDaFaixa(i + 1));
}
constexpr bool algumBootForaDaFaixa(int i) {
  return i != N_ALVOS && (!naFaixa(ALVOS[i].bootSegundos, BOOT_MIN_S, BOOT_MAX_S)
                          || algumBootForaDaFaixa(i + 1));
}

// --- repetidos: compara cada entrada com as SEGUINTES, nunca com as
// anteriores, senao todo par seria contado duas vezes ---
constexpr bool nomeRepetidoCom(int i, int j) {
  return j != N_ALVOS && (mesmaString(ALVOS[i].nome, ALVOS[j].nome)
                          || nomeRepetidoCom(i, j + 1));
}
constexpr bool algumNomeRepetido(int i) {
  return i != N_ALVOS && (nomeRepetidoCom(i, i + 1) || algumNomeRepetido(i + 1));
}
constexpr bool ipRepetidoCom(int i, int j) {
  return j != N_ALVOS && (mesmoIp(ALVOS[i].ip, ALVOS[j].ip, 0)
                          || ipRepetidoCom(i, j + 1));
}
constexpr bool algumIpRepetido(int i) {
  return i != N_ALVOS && (ipRepetidoCom(i, i + 1) || algumIpRepetido(i + 1));
}
constexpr bool macRepetidoCom(int i, int j) {
  return j != N_ALVOS && (mesmoMac(ALVOS[i].mac, ALVOS[j].mac, 0)
                          || macRepetidoCom(i, j + 1));
}
constexpr bool algumMacRepetido(int i) {
  return i != N_ALVOS && (macRepetidoCom(i, i + 1) || algumMacRepetido(i + 1));
}

// --- "copiei o template e esqueci de editar", agora na lista ---
constexpr Ipv4 IP_EXEMPLO  = Ipv4(192, 0, 2, 100);
constexpr Mac  MAC_EXEMPLO = Mac(0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF);
constexpr bool algumIpExemplo(int i) {
  return i != N_ALVOS && (mesmoIp(ALVOS[i].ip, IP_EXEMPLO, 0) || algumIpExemplo(i + 1));
}
constexpr bool algumMacExemplo(int i) {
  return i != N_ALVOS && (mesmoMac(ALVOS[i].mac, MAC_EXEMPLO, 0) || algumMacExemplo(i + 1));
}

static_assert(!algumNomePlaceholder(0),
              "Um dos nomes em SECRET_ALVOS ainda e o do template. Preencha em src/secrets.h.");
static_assert(!algumNomeVazio(0),
              "Um dos nomes em SECRET_ALVOS esta vazio. Todo alvo precisa de nome em src/secrets.h.");
static_assert(!algumNomeComprido(0),
              "Um dos nomes em SECRET_ALVOS passa de 18 caracteres. Acima disso a ocorrencia do historico e truncada em silencio. Encurte o nome em src/secrets.h.");
static_assert(!algumNomeRepetido(0),
              "Dois alvos em SECRET_ALVOS tem o mesmo nome. Os nomes aparecem na pagina e no historico, e iguais tornam impossivel saber de qual maquina se fala.");
static_assert(!algumIpRepetido(0),
              "Dois alvos em SECRET_ALVOS tem o mesmo IP. Confira os enderecos em src/secrets.h.");
static_assert(!algumMacRepetido(0),
              "Dois alvos em SECRET_ALVOS tem o mesmo MAC. Confira os enderecos em src/secrets.h.");
static_assert(!algumIpForaDaFaixa(0),
              "Um octeto de IP em SECRET_ALVOS esta fora de 0..255. Confira em src/secrets.h.");
static_assert(!algumMacForaDaFaixa(0),
              "Um byte de MAC em SECRET_ALVOS esta fora de 0..255. Confira em src/secrets.h.");
static_assert(!algumBootForaDaFaixa(0),
              "Um tempo de boot em SECRET_ALVOS esta fora de 10..600 s. E o tempo que a maquina leva para responder ao ping depois do Wake-on-LAN.");
static_assert(!algumIpExemplo(0),
              "Um IP em SECRET_ALVOS ainda e o do exemplo. Troque em src/secrets.h pelo IP real do alvo.");
static_assert(!algumMacExemplo(0),
              "Um MAC em SECRET_ALVOS ainda e o do exemplo. Troque em src/secrets.h pelo MAC real do alvo.");

// O teto vem ANTES da trava de N_ALVOS == 1 de proposito: com uma lista
// de 13 maquinas as duas disparam, e a do teto e a que diz o que de fato
// precisa mudar.
static_assert(N_ALVOS <= TETO_DE_ALVOS,
              "SECRET_ALVOS tem mais alvos do que o teto do projeto. Veja TETO_DE_ALVOS no main.cpp.");

// ---- TRAVA TEMPORARIA - SAI NA ETAPA 3 ------------------------------
// A etapa 1 troca o CONTRATO de configuracao e nada mais: o firmware
// continua vigiando uma maquina so, pelos apelidos de ALVOS[0].
//
// Sem esta trava, quem pusesse duas maquinas na lista teria a segunda
// IGNORADA EM SILENCIO - a pagina mostraria uma, o ping olharia uma, e
// nada no aparelho diria que a outra existe. E o tipo de falha que so
// aparece no dia em que a maquina esquecida nao acorda.
//
// Ela sai na etapa 3, quando o escalonador passar a percorrer a lista.
static_assert(N_ALVOS == 1,
              "SECRET_ALVOS ainda aceita um alvo so: o firmware desta etapa vigia uma maquina. A lista com varias entra na etapa 3.");

// Comparacao byte a byte com os valores de exemplo, para pegar o "copiei
// o template e esqueci de editar". Continua servindo aos enderecos do
// proprio aparelho, que seguem sendo tres campos soltos no secrets.h.
constexpr bool mesmoVetor(const uint8_t* a, const uint8_t* b, int n) {
  return n == 0 || (*a == *b && mesmoVetor(a + 1, b + 1, n - 1));
}

// Mesmas travas para os enderecos do proprio aparelho.
constexpr uint8_t ESP32_CONFERENCIA[]   = { SECRET_ESP32_IP };
constexpr uint8_t GATEWAY_CONFERENCIA[] = { SECRET_GATEWAY_IP };
constexpr uint8_t MASCARA_CONFERENCIA[] = { SECRET_MASCARA_REDE };

static_assert(sizeof(ESP32_CONFERENCIA) == 4,
              "SECRET_ESP32_IP precisa ter exatamente 4 octetos em src/secrets.h.");
static_assert(sizeof(GATEWAY_CONFERENCIA) == 4,
              "SECRET_GATEWAY_IP precisa ter exatamente 4 octetos em src/secrets.h.");
static_assert(sizeof(MASCARA_CONFERENCIA) == 4,
              "SECRET_MASCARA_REDE precisa ter exatamente 4 octetos em src/secrets.h.");

constexpr uint8_t ESP32_EXEMPLO[]   = { 192, 0, 2, 197 };
constexpr uint8_t GATEWAY_EXEMPLO[] = { 192, 0, 2, 1 };

static_assert(!mesmoVetor(ESP32_CONFERENCIA, ESP32_EXEMPLO, 4),
              "SECRET_ESP32_IP ainda e o exemplo. Escolha em src/secrets.h um IP livre, "
              "fora da faixa de DHCP do roteador.");
static_assert(!mesmoVetor(GATEWAY_CONFERENCIA, GATEWAY_EXEMPLO, 4),
              "SECRET_GATEWAY_IP ainda e o exemplo. Troque em src/secrets.h pelo IP do seu roteador.");

// Enderecos que nenhum aparelho pode ter. Espelham validarConfig().
constexpr bool primeiroOctetoBom(int o) {
  return o != 0 && o != 127 && o < 224;
}
constexpr bool algumIpImpossivel(int i) {
  return i != N_ALVOS && (!primeiroOctetoBom(ALVOS[i].ip.o[0]) || algumIpImpossivel(i + 1));
}
constexpr bool ehDaPlaca(const Ipv4& ip, int k) {
  return k == 4 || (ip.o[k] == ESP32_CONFERENCIA[k] && ehDaPlaca(ip, k + 1));
}
constexpr bool algumIpDaPlaca(int i) {
  return i != N_ALVOS && (ehDaPlaca(ALVOS[i].ip, 0) || algumIpDaPlaca(i + 1));
}
constexpr bool macZerado(const Mac& m, int k) {
  return k == 6 || (m.b[k] == 0 && macZerado(m, k + 1));
}
constexpr bool algumMacImpossivel(int i) {
  return i != N_ALVOS && ((ALVOS[i].mac.b[0] & 1) != 0 || macZerado(ALVOS[i].mac, 0)
                          || algumMacImpossivel(i + 1));
}
constexpr uint32_t MASCARA_INVERTIDA =
    ~(((uint32_t)MASCARA_CONFERENCIA[0] << 24) | ((uint32_t)MASCARA_CONFERENCIA[1] << 16)
      | ((uint32_t)MASCARA_CONFERENCIA[2] << 8) | (uint32_t)MASCARA_CONFERENCIA[3]);

static_assert(!algumIpImpossivel(0),
              "Um IP em SECRET_ALVOS nao pode ser de uma maquina: comeca com 0, 127 ou 224 em diante. Confira em src/secrets.h.");
static_assert(!algumIpDaPlaca(0),
              "Um IP em SECRET_ALVOS e o do proprio ESP32. Ele responderia sempre, e a queda da maquina nunca seria vista.");
static_assert(!algumMacImpossivel(0),
              "Um MAC em SECRET_ALVOS e zerado, de grupo ou de broadcast. Use em src/secrets.h o da placa de rede da maquina.");
static_assert(primeiroOctetoBom(ESP32_CONFERENCIA[0]),
              "SECRET_ESP32_IP nao serve para um aparelho: comeca com 0, 127 ou 224 em diante. Confira em src/secrets.h.");
static_assert(primeiroOctetoBom(GATEWAY_CONFERENCIA[0]),
              "SECRET_GATEWAY_IP nao serve para um roteador: comeca com 0, 127 ou 224 em diante. Confira em src/secrets.h.");
static_assert(MASCARA_INVERTIDA != 0xFFFFFFFFu && MASCARA_INVERTIDA >= 3
                  && (MASCARA_INVERTIDA & (MASCARA_INVERTIDA + 1)) == 0,
              "SECRET_MASCARA_REDE nao e uma mascara valida em src/secrets.h. O comum em casa e 255, 255, 255, 0.");

// A mascara nao tem trava contra o EXEMPLO, de proposito. 255.255.255.0 e a
// mascara legitima da grande maioria das redes domesticas: rejeitar o
// valor de exemplo daria falso positivo em quase toda instalacao real, e
// obrigaria a inventar um valor "nao-exemplo" que provavelmente estaria
// errado. So a quantidade de octetos e o formato sao conferidos.

// Distingue a PRIMEIRA conexao de uma reconexao. Sem isso o boot
// anunciava "Wi-Fi desconectado" e gravava "Wi-Fi caiu" no historico,
// descrevendo uma queda que nunca houve - a mesma funcao serve os dois
// casos, e ate aqui ela so sabia dizer um deles. Comeca falsa a cada
// boot de proposito: depois de um reinicio, a conexao seguinte e mesmo
// uma primeira conexao daquele ciclo de vida.
bool jaConectouWiFi = false;

WiFiUDP udp;
WebServer server(80);

// Prototipo. A definicao esta la embaixo, junto das outras funcoes do
// servidor web, mas alvoResponde() chama atenderWeb() bem antes disso no
// arquivo - e .cpp nao tem prototipagem automatica.
void atenderWeb();

enum EstadoAlvo { DESCONHECIDO, ONLINE, OFFLINE };

// O estado da vigilancia de UMA maquina.
//
// vigilancia[] e um vetor PARALELO a carga.config.maquinas[]: vigilancia[i]
// descreve maquinas[i], e MAQUINAS_MAX dimensiona os dois. Sem alocacao dinamica e sem String, pela mesma razao
// do historico: o aparelho fica meses ligado, e memoria de tamanho
// variavel neste caminho e fragmentacao garantida.
//
// Ate a v1.0 estes campos eram cinco variaveis globais soltas. Com uma
// maquina dava no mesmo; com duas, cada uma teria que virar um vetor
// separado, e nada impediria que alguem esquecesse de indexar uma delas -
// defeito que nao aparece no teste e sim meses depois, na maquina que
// ninguem olha.
struct Vigilancia {
  EstadoAlvo    estado;

  // Momento da ultima transicao de estado, para a pagina dizer ha quanto
  // tempo a maquina esta como esta.
  unsigned long estadoDesde;

  // QUANDO a ultima verificacao TERMINOU - nunca quando a proxima
  // acontecera. A diferenca entre as duas formas nao e estilo, e esta
  // explicada no escalonador, no loop().
  unsigned long ultimaVerificacao;

  // Quanto esperar depois dela. Muda conforme o caso: o intervalo normal
  // de monitoramento, o tempo de boot declarado na lista, ou o intervalo
  // espacado de retentativa.
  unsigned long intervalo;

  // Wake-on-LAN enviados desde a ultima vez que a maquina subiu. Zera
  // quando ela sobe.
  int tentativasWol;

  // Wake-on-LAN enviados A ESTA MAQUINA, sem nunca zerar.
  //
  // O nome antigo era totalWolDesdeBoot, e enganava: "desde o boot"
  // descreve onde ele vive (RAM comum, que o reinicio apaga), nao o que
  // ele conta. Com um alvo so os dois sentidos coincidiam; com varios,
  // cada maquina tem o seu, e um nome que fala do aparelho no contador de
  // uma maquina manda para o lugar errado quem for ler.
  int wolTotal;
};

Vigilancia vigilancia[MAQUINAS_MAX];

// ---------------------------------------------------------------
// Configuracao em uso
// ---------------------------------------------------------------
Carga carga;

// O secrets.h no formato da configuracao salva.
void configuracaoCompilada(Config& c) {
  memset(&c, 0, sizeof(c));   // os restos dos textos entram na impressao
  snprintf(c.ssid, sizeof(c.ssid), "%s", SECRET_WIFI_SSID);
  snprintf(c.senha, sizeof(c.senha), "%s", SECRET_WIFI_PASSWORD);
  memcpy(c.ip, ESP32_CONFERENCIA, 4);
  memcpy(c.gateway, GATEWAY_CONFERENCIA, 4);
  memcpy(c.mascara, MASCARA_CONFERENCIA, 4);
  c.total = N_ALVOS;
  for (int i = 0; i < N_ALVOS; i++) {
    Maquina& m = c.maquinas[i];
    snprintf(m.nome, sizeof(m.nome), "%s", ALVOS[i].nome);
    // Os int do secrets.h ja passaram pelas travas de faixa: cabem em um byte.
    for (int k = 0; k < 4; k++) m.ip[k] = (uint8_t)ALVOS[i].ip.o[k];
    for (int k = 0; k < 6; k++) m.mac[k] = (uint8_t)ALVOS[i].mac.b[k];
    m.bootSegundos = (uint16_t)ALVOS[i].bootSegundos;
  }
}

// ---------------------------------------------------------------
// Historico de ocorrencias
// ---------------------------------------------------------------
// O vetor, os textos de Wi-Fi e as contas de tempo moram em historico.h,
// sem nada de Arduino, para poderem ser testados no PC. Aqui fica so a
// ponte: o vetor global e o millis().

// Se HISTORICO_TEXTO mudar, a conta do ALVO_NOME_MAX (la em cima, junto dos
// static_assert do nome) deixa de valer. Esta trava obriga a refazer.
static_assert(HISTORICO_TEXTO == HISTORICO_TEXTO_ESPELHO,
              "HISTORICO_TEXTO mudou. Refaca a conta do ALVO_NOME_MAX, que "
              "dimensiona o nome do alvo a partir deste tamanho.");

Historico historico;   // global, entao nasce zerado

// printf-like, mas escrevendo direto no espaco ja reservado.
void registrar(const char* formato, ...) {
  va_list args;
  va_start(args, formato);
  registrarEm(historico, millis(), formato, args);
  va_end(args);
}

// ---------------------------------------------------------------
// Carga da configuracao, uma vez por boot
// ---------------------------------------------------------------
// A senha nunca sai daqui: na serial e no historico so a origem e o erro.
void carregarConfiguracao() {
  Config compilada;
  configuracaoCompilada(compilada);
  MemoriaNvs memoria;
  carregarConfig(memoria, compilada, carga, N_ALVOS);

  Serial.print("Configuracao: ");
  Serial.println(textoOrigem(carga.origem));
  for (int aviso = 1; aviso <= AVISO_SECRETS_RUIM; aviso <<= 1) {
    if (!(carga.avisos & aviso)) continue;
    char texto[HISTORICO_TEXTO];
    textoAviso(texto, sizeof(texto), carga, aviso);
    Serial.println(texto);
    registrar("%s", texto);
  }
}

// ---------------------------------------------------------------
// Reinicio com o motivo preservado
// ---------------------------------------------------------------
// O historico acima vive na RAM comum, entao um reinicio o apaga. Isso
// deixava um buraco justamente no que mais importa: os eventos que
// disparam o reinicio eram os unicos que nunca chegavam a aparecer na
// pagina, porque o proprio reinicio que eles anunciavam os destruia.
//
// A solucao aqui e minima de proposito - so o contador e o motivo do
// ultimo reinicio, em RTC RAM, que sobrevive ao reset por software.
// Mover o historico inteiro para ca traria o problema dos horarios:
// millis() zera no boot, e as entradas antigas passariam a mentir sobre
// quando aconteceram.
//
// A RTC RAM NAO sobrevive a queda de energia, e essa e a semantica
// desejada: falta de luz nao e sintoma de defeito, e o contador deve
// mesmo voltar a zero. A palavra magica distingue dado nosso de lixo
// depois de um power-on, quando a regiao vem com qualquer coisa.
const uint32_t RTC_MAGIA = 0x5E4E7114;

// RTC_NOINIT_ATTR, e NAO RTC_DATA_ATTR. A diferenca nao aparece no nome
// e custou um defeito silencioso: RTC_DATA_ATTR poe a variavel na secao
// .rtc.data, que e PROGBITS e faz parte de um segmento LOAD do binario -
// ou seja, o bootloader a recopia da flash a CADA boot, por cima do que
// estava na RTC RAM. Ela sobrevive ao deep sleep, que nao usamos, e nao
// sobrevive ao reset, que e o unico caso que nos interessa. O resultado
// era o contador preso em zero para sempre: a palavra magica nunca casava,
// porque nunca havia lixo para distinguir - havia sempre zero vindo da
// flash. RTC_NOINIT_ATTR poe na .rtc_noinit, que e NOBITS e fica fora de
// qualquer LOAD: ninguem escreve nela no boot, entao o valor atravessa o
// reset e vem com lixo de verdade depois de um power-on, que e exatamente
// o que a palavra magica acima existe para peneirar.
//
// Se um dia isso voltar para RTC_DATA_ATTR, o contador volta a mentir sem
// emitir erro nenhum. Para conferir: xtensa-esp32-elf-readelf -S no .elf,
// e os simbolos tem que cair em .rtc_noinit.
RTC_NOINIT_ATTR uint32_t rtcMagia;
RTC_NOINIT_ATTR uint32_t rtcReinicios;
RTC_NOINIT_ATTR char     rtcMotivo[48];

// Caminho unico de reinicio: nenhum ESP.restart() solto no resto do
// arquivo. Assim nao existe reinicio sem motivo registrado.
void reiniciar(const char* motivo) {
  snprintf(rtcMotivo, sizeof(rtcMotivo), "%s", motivo);
  rtcReinicios++;
  rtcMagia = RTC_MAGIA;
  Serial.flush();
  delay(100);
  ESP.restart();
}

// ---------------------------------------------------------------
// Wake-on-LAN
// ---------------------------------------------------------------

// Retorna true so se a pilha de rede aceitou o pacote. Sem esse
// retorno o programa imprimia "enviado" mesmo quando o envio falhava.
bool enviarMagicPacket(const Maquina& alvo) {
  byte pacote[102];

  // 6 bytes 0xFF = assinatura fixa que identifica um magic packet
  for (int i = 0; i < 6; i++) {
    pacote[i] = 0xFF;
  }

  // MAC do alvo repetido 16x (6 x 16 = 96 bytes)
  for (int i = 0; i < 16; i++) {
    memcpy(&pacote[6 + i * 6], alvo.mac, 6);
  }

  if (udp.beginPacket(BROADCAST_IP, WOL_PORT) != 1) {
    return false;
  }
  udp.write(pacote, sizeof(pacote));
  return udp.endPacket() == 1;
}

// Dispara o magic packet REPETICOES vezes. Retorna quantas sairam.
int acordarAlvo(const Maquina& alvo) {
  int enviados = 0;
  for (int i = 0; i < REPETICOES; i++) {
    if (enviarMagicPacket(alvo)) enviados++;
    delay(200);
  }
  return enviados;
}

// ---------------------------------------------------------------
// Ping (ICMP) - wrapper bloqueante sobre a API assincrona do ESP-IDF
// ---------------------------------------------------------------

static volatile bool     pingFinalizado = false;
static volatile uint32_t pingRespostas  = 0;

static void aoFinalizarPing(esp_ping_handle_t hdl, void* args) {
  uint32_t recebidas = 0;
  esp_ping_get_profile(hdl, ESP_PING_PROF_REPLY, &recebidas, sizeof(recebidas));
  pingRespostas  = recebidas;
  pingFinalizado = true;
}

// true = o alvo respondeu pelo menos um ICMP echo.
// Uma unica perda de pacote nao derruba o diagnostico: sao
// PINGS_POR_CHECAGEM tentativas e basta uma resposta.
//
// O false desta funcao tem um significado unico: o alvo nao
// respondeu. Falha do proprio ESP32 nunca sai por aqui como false -
// nesses casos o aparelho reinicia. A razao e que quem chama usa o
// false como "o alvo esta desligado" e reage mandando Wake-on-LAN;
// se um defeito local virasse esse mesmo false, a sentinela passaria
// a martelar WoL para sempre num alvo que talvez esteja no ar,
// e o log culparia o alvo por um problema que e daqui.
bool alvoResponde(const Maquina& alvo) {
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();

  IPAddress ip(alvo.ip);

  ip_addr_t destino;
  memset(&destino, 0, sizeof(destino));
  destino.type = IPADDR_TYPE_V4;
  // IPAddress e ip4_addr_t guardam os octetos na mesma ordem,
  // entao o cast direto e valido nas duas pontas.
  destino.u_addr.ip4.addr = (uint32_t)ip;

  cfg.target_addr = destino;
  cfg.count       = PINGS_POR_CHECAGEM;
  cfg.timeout_ms  = PING_TIMEOUT_MS;
  cfg.interval_ms = PING_INTERVALO_MS;

  esp_ping_callbacks_t cbs = {};
  cbs.on_ping_end = aoFinalizarPing;

  pingFinalizado = false;
  pingRespostas  = 0;

  esp_ping_handle_t hdl = NULL;
  if (esp_ping_new_session(&cfg, &cbs, &hdl) != ESP_OK || hdl == NULL) {
    Serial.println("  [erro] nao foi possivel criar a sessao de ping");
    // Nao da para criar a sessao quando falta heap ou nao ha socket
    // livre - as duas coisas sao doenca do ESP32, e nenhuma delas diz
    // nada sobre o alvo. Seguir daqui como se fosse "alvo caido"
    // renderia WoL a toa e um log mentiroso. Pior: se for falta de
    // heap, o quadro so piora a cada ciclo. Reiniciar devolve a memoria
    // e os sockets ao estado inicial, que e o unico jeito de sair
    // dessa daqui de dentro.
    reiniciar("falha ao criar a sessao de ping");
    return false;   // inalcancavel: reiniciar() nao retorna
  }

  if (esp_ping_start(hdl) != ESP_OK) {
    Serial.println("  [erro] nao foi possivel iniciar a sessao de ping");
    // A sessao existe mas nao arrancou: sobrou a task, o timer ou algum
    // recurso interno. De novo, defeito local e nao diagnostico do alvo.
    // Sem stop() aqui porque nada chegou a rodar - so o delete, para nao
    // deixar a sessao pendurada antes do reboot.
    esp_ping_delete_session(hdl);
    reiniciar("falha ao iniciar a sessao de ping");
    return false;   // inalcancavel: reiniciar() nao retorna
  }

  // Teto de seguranca: se o callback nunca vier, nao trava o loop.
  // A folga de 5000UL e generosa de proposito. Com uma folga apertada,
  // um atraso benigno estouraria o prazo e seria confundido com defeito;
  // com esta, estourar significa que a task do ping realmente nao
  // terminou, e ai o reboot abaixo se justifica.
  const unsigned long teto =
      PINGS_POR_CHECAGEM * (PING_TIMEOUT_MS + PING_INTERVALO_MS) + 5000UL;
  const unsigned long inicio = millis();
  while (!pingFinalizado && (millis() - inicio) < teto) {
    atenderWeb();
    delay(50);
  }

  if (!pingFinalizado) {
    Serial.println("  [erro] a sessao de ping nao terminou dentro do prazo");
    // O callback nunca veio. A task do ping travou ou morreu, e sem ela
    // pingRespostas fica em zero para sempre - o que sairia daqui como
    // "alvo desligado" em toda checagem seguinte, indefinidamente.
    // E o pior dos tres casos justamente por ser silencioso: a sentinela
    // continuaria "funcionando", so que cega. Encerra a sessao pelo
    // caminho normal e reinicia, que e o que recupera a task.
    esp_ping_stop(hdl);
    esp_ping_delete_session(hdl);
    reiniciar("ping sem retorno dentro do prazo");
    return false;   // inalcancavel: reiniciar() nao retorna
  }

  // Obrigatorio: sem o delete a sessao vaza memoria a cada checagem,
  // e este dispositivo roda por meses sem reiniciar.
  esp_ping_stop(hdl);
  esp_ping_delete_session(hdl);

  return pingRespostas > 0;
}

// ---------------------------------------------------------------
// Wi-Fi
// ---------------------------------------------------------------

// Mantem a conexao viva. O Wi-Fi cai eventualmente em qualquer
// dispositivo que fica meses ligado; sem isso o ping falharia e o
// firmware acharia que o alvo caiu, mandando WoL a toa.
void garantirWiFi() {
  if (WiFi.status() == WL_CONNECTED) return;

  if (jaConectouWiFi) {
    Serial.println("Wi-Fi desconectado. Reconectando...");
    registrarQuedaWifi(historico, millis());
  } else {
    Serial.println("Conectando no Wi-Fi...");
    registrar("Conectando no Wi-Fi");
  }

  // Fecha o socket UDP antes de reconectar. O WiFiUDP reaproveita o
  // mesmo socket para sempre depois de criado (beginPacket retorna cedo
  // se udp_server != -1), entao sem este stop() o magic packet
  // continuaria saindo por um socket criado na sessao de rede anterior.
  udp.stop();

  WiFi.disconnect();

  // ---------------- IP FIXO - inicio do bloco ----------------
  // Fica aqui, e nao so no setup(), para valer tambem em toda reconexao:
  // assim a configuracao nao depende da ordem das chamadas la em cima.
  //
  // PARA VOLTAR A DHCP: comente a linha WiFi.config abaixo. O aparelho
  // passa a pegar endereco do roteador, e o IP obtido aparece na serial
  // logo depois de "Wi-Fi OK. IP do ESP32:". A pagina de status continua
  // funcionando, so que num endereco que pode mudar sem aviso.
  //
  // O IP do ESP32 precisa estar FORA da faixa de DHCP do roteador. Dentro
  // dela, o roteador pode entregar o mesmo endereco a outro aparelho e
  // criar conflito - os dois somem da rede de forma intermitente, que e
  // dos sintomas mais chatos de diagnosticar.
  const Config& c = carga.config;
  WiFi.config(IPAddress(c.ip), IPAddress(c.gateway), IPAddress(c.mascara),
              IPAddress(c.gateway));
  // ---------------- IP FIXO - fim do bloco -------------------

  WiFi.begin(c.ssid, c.senha);

  const unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED) {
    if (millis() - inicio > WIFI_TIMEOUT_MS) {
      Serial.println();
      Serial.println("FALHA: nao conectou no Wi-Fi dentro do timeout.");
      Serial.println("Confira SSID/senha em src/secrets.h.");
      Serial.println("Confira tambem se a rede e 2.4 GHz (o ESP32 nao fala 5 GHz).");
      Serial.print("Reiniciando em ");
      Serial.print(ESPERA_ANTES_DE_REINICIAR_MS / 1000UL);
      Serial.println("s para tentar de novo...");
      Serial.flush();
      delay(ESPERA_ANTES_DE_REINICIAR_MS);
      // dispositivo sem operador: tem que se recuperar sozinho
      reiniciar("Wi-Fi nao conectou dentro do prazo");

      // ----------------------------------------------------------------
      // ALTERNATIVA AVALIADA E MANTIDA INATIVA: retentar sem reiniciar
      // ----------------------------------------------------------------
      // PROPOSITO
      //   Se o roteador ficar fora do ar por muito tempo, o ESP.restart()
      //   acima vira um ciclo de reboot a cada ~3min10s (3 min de timeout
      //   + 10 s de espera), indefinidamente. A alternativa seria insistir no
      //   Wi-Fi aqui mesmo, sem nunca reiniciar.
      //
      // SOLUCAO PROPOSTA
      //   Trocar as tres linhas acima (println + delay + ESP.restart) por:
      //
      //     inicio = millis();          // rearma o timeout e continua
      //     WiFi.disconnect();
      //     WiFi.begin(c.ssid, c.senha);
      //     continue;
      //
      //   'inicio' precisa deixar de ser const para isso funcionar.
      //
      // POR QUE ESTA INATIVA
      //   1. O restart limpa fragmentacao de heap acumulada. Num aparelho
      //      que roda por meses sem parar, isso e uma vantagem real, nao
      //      um efeito colateral: o reboot periodico e higiene.
      //   2. O custo que o reboot tinha era desgaste de flash, porque
      //      cada WiFi.begin() escrevia na NVS. Com o WiFi.persistent(false)
      //      no setup(), esse custo deixou de existir.
      //   3. O estado perdido no reboot (estado, tentativasWol) e barato
      //      de reconstruir: o primeiro ciclo apos o boot ja pinga e
      //      redescobre se o alvo esta no ar.
      //
      //   Ou seja: o ciclo de reboot nao e um defeito a corrigir, e o
      //   comportamento de recuperacao escolhido. Este bloco fica aqui
      //   para registrar que a alternativa foi considerada, e por que
      //   nao foi adotada.
      // ----------------------------------------------------------------
    }
    delay(300);
    Serial.print(".");
  }

  Serial.println();
  Serial.print("Wi-Fi OK. IP do ESP32: ");
  Serial.println(WiFi.localIP());
  // Quanto tempo levou entra no historico de proposito, e e a compensacao
  // por ter subido o timeout para 3 min. Antes, quando o AP ficava em mau
  // estado, o aparelho reiniciava e o motivo gravado na RTC RAM
  // ("Wi-Fi nao conectou dentro do prazo") era o unico sinal de que algo
  // errado tinha acontecido - foi ele que revelou a causa da investigacao
  // de setembro. Com 3 min o aparelho passa a aguentar o episodio sem
  // reiniciar, e aquele sinal desapareceria.
  //
  // A duracao substitui o sinal com vantagem: um valor alto diz que a rede
  // demorou a aceitar o aparelho, e como agora ele NAO reinicia, o registro
  // sobrevive na RAM em vez de ser apagado pelo proprio reinicio que o
  // anunciava. Reconexao normal marca 0 ou 1 s e nao polui.
  const unsigned long levou = (millis() - inicio) / 1000UL;
  if (jaConectouWiFi) {
    registrarVoltaWifi(historico, millis(), levou);
  } else {
    registrar("Wi-Fi conectado apos %lu s", levou);
  }
  jaConectouWiFi = true;

  // O socket de escuta do servidor nao sobrevive a queda da interface -
  // mesmo motivo que ja obriga o udp.stop() logo acima. Sem este par
  // stop/begin a pagina para de abrir depois da primeira reconexao, e
  // ninguem descobre ate o dia em que for precisar dela.
  server.stop();
  server.begin();
}

// DESATIVADA NA ETAPA 2 DA FASE 2. Nao apagada: o raciocinio abaixo e
// citado por outros pontos do arquivo, e a funcao volta a ser util se
// algum dia o projeto precisar de uma espera bloqueante de novo.
//
// Ela era chamada pelo loop() para esperar o intervalo de monitoramento e
// o tempo de boot pos-WoL. Quem faz esse papel agora e o escalonador, que
// nao espera: agenda a proxima verificacao e devolve o controle ao laco.
// Com uma maquina o efeito visivel e o mesmo; com varias, esperar aqui
// dentro prenderia todas as outras pelo tempo de uma.
//
// PARA REATIVAR: tire o comentario do corpo abaixo. A regra da subtracao
// de millis() continua valendo para qualquer espera nova.
//
// Espera em blocos curtos em vez de um delay() unico de 5 minutos, para
// que o servidor web seja atendido durante a espera. Com blocos de 1s a
// pagina demorava ate um segundo para responder cada requisicao, o que
// na pratica a fazia parecer travada.
// A subtracao de unsigned long trata o overflow de millis()
// (~49 dias) corretamente - por isso nao se compara millis() > alvo.
//
// EXCECAO, e e a unica no arquivo: o reinicio periodico, no inicio do
// loop(), compara millis() > REINICIO_PERIODICO_MS direto. Ali a
// comparacao vale porque a referencia nao e um instante qualquer, e sim
// o boot, onde millis() e exatamente 0 - a subtracao seria por zero e
// nao mudaria nada. E vale tambem porque 24 h esta muito longe do
// estouro: o aparelho reinicia e millis() recomeca do zero muito antes
// de chegar perto dos ~49,7 dias. Fora essas duas condicoes juntas a
// regra de cima continua valendo, e por isso ha um static_assert junto
// da constante travando o valor bem abaixo do estouro.
// void esperar(unsigned long ms) {
//   const unsigned long inicio = millis();
//   while (millis() - inicio < ms) {
//     atenderWeb();
//     delay(50);
//   }
// }

void imprimirMacAlvo(const Maquina& alvo) {
  for (int i = 0; i < 6; i++) {
    if (alvo.mac[i] < 0x10) Serial.print("0");
    Serial.print(alvo.mac[i], HEX);
    if (i < 5) Serial.print(":");
  }
}

// ---------------------------------------------------------------
// Pagina de status
// ---------------------------------------------------------------
// Sem JavaScript e sem recurso externo de proposito: a pagina precisa
// abrir mesmo com a internet fora, que e justamente quando alguem vai
// querer olhar o estado do servidor de casa. O meta refresh basta.
//
// Os buffers abaixo sao locais e de tamanho fixo, pela mesma razao do
// historico: nada de String nesta rota, que pode ser chamada muitas
// vezes por minuto se alguem deixar a aba aberta.

// O WebServer so processa requisicao quando handleClient() e chamado.
// Como o laco principal passa ate 5 minutos parado esperando, sem isso a
// pagina responderia apenas nas frestas entre as esperas e pareceria
// quebrada. Por isso esta funcao e chamada de dentro de cada laco que
// dorme.
void atenderWeb() {
  server.handleClient();
}

// formatarDuracao() mora em historico.h, que tambem precisa dela.

const char* nomeEstado(EstadoAlvo estado) {
  switch (estado) {
    case ONLINE:  return "ONLINE";
    case OFFLINE: return "OFFLINE";
    default:      return "verificando";
  }
}

// Envia um pedaco de HTML sem criar String. O overload (const char*,
// size_t) do WebServer escreve direto no socket; a versao que recebe
// String alocaria e liberaria um bloco a cada chamada.
//
// O nome traz o "Html" porque num arquivo cujo assunto principal e
// disparar pacote de rede, uma funcao chamada so "enviar" ao lado de
// enviarMagicPacket() se le errado.
inline void enviarHtml(const char* s) {
  server.sendContent(s, strlen(s));
}

// Um cartao por maquina vigiada. Esta funcao existe separada de proposito:
// e o trecho que se repete, uma vez por maquina da configuracao. Tudo
// que e especifico de uma maquina esta aqui dentro - nome, estado, ha
// quanto tempo, endereco e os contadores dela - e nada do aparelho.
//
// Recebe a maquina e o estado dela por parametro, e nao le global nenhuma.
void emitirBlocoMaquina(unsigned long agora, const Maquina& alvo,
                        const Vigilancia& v) {
  // Mesma regra do buffer de paginaStatus: o snprintf trunca em silencio e
  // o corte cai dentro de uma tag.
  //
  // O maior snprintf DESTA funcao e o cabecalho do cartao: 96 bytes de HTML
  // literal, mais ate 108 do nome da maquina (18 sinais, cada um trocado por
  // ate 6 letras), 3 da classe de cor, 11 de "verificando" e 20 da duracao.
  // Pior caso ~238 bytes.
  //
  // A tabela vem em tres snprintf e nao em um: as seis linhas juntas
  // passariam de 320 bytes. Nao junte.
  char buf[320];
  char t1[32], t2[32];
  char nome[(sizeof(alvo.nome) - 1) * 6 + 1];
  escaparHtml(nome, sizeof(nome), alvo.nome);

  // Nome em cima, em cor neutra; o estado colorido logo abaixo. Juntar os
  // dois na mesma linha pintava o nome da maquina de verde, o que lia como
  // se o nome fizesse parte do estado.
  formatarDuracao(t1, sizeof(t1), agora - v.estadoDesde);
  const char* cor =
      (v.estado == ONLINE) ? "on" : (v.estado == OFFLINE ? "off" : "unk");
  snprintf(buf, sizeof(buf),
           "<div class='maq'><div class='nome'>%s</div>"
           "<div class='big %s'>%s</div><div class='t'>ha %s</div><table>",
           nome, cor, nomeEstado(v.estado), t1);
  enviarHtml(buf);

  // Identificacao da maquina, da configuracao em uso.
  //
  // O IP sai dos quatro octetos da lista, e nao de IPAddress::toString():
  // aquela chamada devolve String, ou seja, uma alocacao de heap por
  // requisicao, na pagina que se atualiza a cada 10 s. O texto produzido e
  // o mesmo.
  snprintf(buf, sizeof(buf),
           "<tr><td>IP</td><td>%d.%d.%d.%d</td></tr>"
           "<tr><td>MAC</td><td>%02X:%02X:%02X:%02X:%02X:%02X</td></tr>",
           alvo.ip[0], alvo.ip[1], alvo.ip[2], alvo.ip[3],
           alvo.mac[0], alvo.mac[1], alvo.mac[2],
           alvo.mac[3], alvo.mac[4], alvo.mac[5]);
  enviarHtml(buf);

  // Ritmo da vigilancia desta maquina.
  formatarDuracao(t1, sizeof(t1), agora - v.ultimaVerificacao);
  const unsigned long decorrido = agora - v.ultimaVerificacao;
  if (v.intervalo > decorrido) {
    formatarDuracao(t2, sizeof(t2), v.intervalo - decorrido);
  } else {
    snprintf(t2, sizeof(t2), "agora");
  }
  snprintf(buf, sizeof(buf),
           "<tr><td>Ultima verificacao</td><td>ha %s</td></tr>"
           "<tr><td>Proxima em</td><td>%s</td></tr>",
           t1, t2);
  enviarHtml(buf);

  // Os contadores de Wake-on-LAN sao desta maquina, nao do aparelho.
  // Tres snprintf e nao um: as seis linhas juntas passam de 320 bytes, e o
  // truncamento do snprintf e silencioso e cai no meio de uma tag.
  snprintf(buf, sizeof(buf),
           "<tr><td>WoL desde a ultima subida</td><td>%d</td></tr>"
           "<tr><td>WoL total desde o boot do ESP32</td><td>%d</td></tr>"
           "</table></div>",
           v.tentativasWol, v.wolTotal);
  enviarHtml(buf);
}

void paginaStatus() {
  const unsigned long agora = millis();
  // Buffer unico, reaproveitado a cada pedaco. O snprintf trunca em
  // SILENCIO, e o corte cai no meio de uma tag HTML, quebrando a pagina sem
  // nenhum sinal de erro - por isso a folga e grande de proposito.
  //
  // O maior snprintf DESTA funcao e o dos reinicios: 88 bytes de HTML
  // literal, mais ate 10 do contador e ate 47 do rtcMotivo, que e um
  // char[48]. Pior caso ~145 bytes, menos da metade do buffer.
  //
  // Os pedacos de uma maquina nao estao aqui: foram para
  // emitirBlocoMaquina(), que tem buffer proprio e conta propria.
  char buf[320];
  char t1[32];

  // Transmissao em blocos (chunked): a pagina nunca existe inteira na
  // memoria. Montar tudo numa String antes de enviar pediria ~4 KB de
  // heap por requisicao, e com o refresh de 10s isso seria dezenas de
  // milhares de alocacoes por dia - o churn que o resto do projeto evita.
  server.setContentLength(CONTENT_LENGTH_UNKNOWN);
  server.send(200, "text/html; charset=utf-8", "");

  enviarHtml("<!DOCTYPE html><html lang='pt-br'><head><meta charset='utf-8'>"
         "<meta name='viewport' content='width=device-width,initial-scale=1'>"
         "<meta http-equiv='refresh' content='10'>"
         "<title>Sentinela Wake-on-LAN</title><style>"
         "body{font-family:system-ui,sans-serif;margin:0 auto;padding:16px;"
         "max-width:1200px;background:#12141a;color:#e6e6e6;line-height:1.5}"
         // A grade quer largura; texto corrido nao. Os blocos que nao sao
         // cartao ficam num comprimento de linha legivel.
         "body>h2,body>ul,body>table{max-width:680px}"
         "h1{font-size:1.1rem;margin:0 0 4px}"
         "h2{font-size:.8rem;text-transform:uppercase;letter-spacing:.05em;"
         "color:#8a93a6;margin:22px 0 6px;font-weight:600}"
         ".big{font-size:1.7rem;font-weight:700;margin:1px 0 0;line-height:1.2}"
         ".on{color:#4ade80}.off{color:#f87171}.unk{color:#facc15}"
         // O MAXIMO DA COLUNA E FIXO (340px) E NAO 1fr, DE PROPOSITO.
         // Com 1fr o maximo vira "cresca para ocupar o que sobrar", e um
         // cartao sozinho se estica pela largura toda do monitor - foi o
         // que deixou a pagina feia no PC. Com teto proprio, o cartao tem
         // o mesmo tamanho havendo uma maquina ou dez, e o justify-content
         // centraliza o conjunto em vez de encostar num canto.
         //
         // O min(100%,300px) do minimo evita estouro horizontal em tela
         // mais estreita que 300px: ali o cartao passa a valer 100%.
         // Nao troque por 1fr.
         ".maqs{display:grid;gap:14px;margin:12px 0 20px;justify-content:center;"
         "grid-template-columns:repeat(auto-fit,minmax(min(100%,300px),340px))}"
         ".maq{background:#171a21;border:1px solid #262a35;border-radius:10px;"
         "padding:14px 16px}"
         ".nome{font-size:1.1rem;font-weight:600;color:#e6e6e6}"
         ".maq table{margin-top:12px}"
         ".maq tr:last-child td{border-bottom:none}"
         "table{width:100%;border-collapse:collapse;font-size:.9rem}"
         "td{padding:6px 0;border-bottom:1px solid #262a35;vertical-align:top}"
         "td:first-child{color:#8a93a6;width:48%}"
         "ul{padding:0;margin:0}"
         "li{font-size:.85rem;padding:6px 0;border-bottom:1px solid #262a35;"
         "list-style:none}"
         ".t{color:#8a93a6;font-variant-numeric:tabular-nums}"
         ".nota{color:#6b7280;font-size:.75rem;margin-top:6px}"
         "</style></head><body><h1>Sentinela Wake-on-LAN</h1>");

  // ORDEM DA PAGINA, e ela tem uma razao:
  //   1. as maquinas vigiadas, que e a pergunta que traz alguem aqui;
  //   2. as ocorrencias, que explicam o que aconteceu com elas;
  //   3. o aparelho, por ultimo - quem olha o firmware e a si mesmo nao
  //      esta com pressa.
  // Com varias maquinas, so o passo 1 cresce, e cresce por repeticao.
  // O contentor da grade fica AQUI, e nao dentro de emitirBlocoMaquina():
  // ele e de todas as maquinas, nao de uma. Com varias, o laco abaixo
  // repete e o CSS faz o resto - empilhado no celular, lado a lado no PC,
  // sem media query e sem JavaScript:
  //
  //   repeat(auto-fit, minmax(min(100%, 300px), 340px))
  //
  // O MAXIMO DA COLUNA E FIXO (340px) E NAO 1fr, E ISSO E DELIBERADO.
  // Com 1fr o maximo vira "cresca para ocupar o que sobrar", e um cartao
  // sozinho se estica pela largura inteira do monitor - foi exatamente o
  // que deixou a pagina feia no PC. Com teto proprio, o cartao tem o mesmo
  // tamanho havendo uma maquina ou dez, e o justify-content centraliza o
  // conjunto em vez de encosta-lo num canto.
  //
  // Trocar por 1fr "para simplificar" traz o problema de volta. O
  // min(100%, 300px) do minimo tambem nao e enfeite: sem ele, tela mais
  // estreita que 300px ganha rolagem horizontal.
  enviarHtml("<div class='maqs'>");
  for (int i = 0; i < carga.config.total; i++) {
    emitirBlocoMaquina(agora, carga.config.maquinas[i], vigilancia[i]);
  }
  enviarHtml("</div>");

  // Ocorrencias, da mais recente para a mais antiga. Vale para todas as
  // maquinas: quando houver mais de uma, o texto de cada ocorrencia ja
  // carrega o nome (ver registrar()).
  enviarHtml("<h2>Ocorrencias</h2><ul>");
  if (historico.total == 0) {
    enviarHtml("<li>nenhuma ainda</li>");
  } else {
    for (int i = 0; i < historico.total; i++) {
      const Ocorrencia& o = ocorrencia(historico, i);
      formatarDuracao(t1, sizeof(t1), agora - o.quando);
      snprintf(buf, sizeof(buf),
               "<li><span class='t'>ha %s</span><br>", t1);
      enviarHtml(buf);
      // A ocorrencia carrega nome de maquina. Em buffer proprio: com todos os
      // sinais trocados nao caberia em buf.
      char texto[(HISTORICO_TEXTO - 1) * 6 + 1];
      escaparHtml(texto, sizeof(texto), o.texto);
      enviarHtml(texto);
      // Quando foi cada queda de Wi-Fi, se a linha agrupa mais de uma. Vai
      // em buffer proprio: a lista cheia nao cabe em buf.
      char quedas[QUEDAS_TEXTO];
      formatarQuedas(quedas, sizeof(quedas), o, agora);
      if (quedas[0] != '\0') {
        enviarHtml("<br><span class='t'>");
        enviarHtml(quedas);
        enviarHtml("</span>");
      }
      enviarHtml("</li>");
    }
  }
  enviarHtml("</ul>");

  // O aparelho, por ultimo.
  enviarHtml("<h2>ESP32</h2><table>");

  // Mesma informacao do banner de boot, para quem so tem a pagina a mao.
  // Vale a ressalva do setup(): __DATE__ e __TIME__ congelam no momento
  // em que o main.cpp e compilado, e uma compilacao incremental que nao
  // o recompile carrega o carimbo antigo para dentro do binario novo.
  // Por isso o build de validacao do projeto e sempre do zero.
  snprintf(buf, sizeof(buf),
           "<tr><td>Firmware</td><td>%s<br><span class='t'>compilado em %s %s"
           "</span></td></tr>",
           FIRMWARE_VERSAO, __DATE__, __TIME__);
  enviarHtml(buf);

  formatarDuracao(t1, sizeof(t1), agora);
  snprintf(buf, sizeof(buf), "<tr><td>Ligado ha</td><td>%s</td></tr>", t1);
  enviarHtml(buf);
  snprintf(buf, sizeof(buf), "<tr><td>IP</td><td>%s</td></tr>",
           WiFi.localIP().toString().c_str());
  enviarHtml(buf);

  // ---- OCULTO NA PAGINA - inicio ----------------------------------
  // Tres linhas sairam daqui a pedido do dono: heap livre, minimo desde
  // o boot, e o MAC do proprio ESP32. Nao foram apagadas porque sao uteis
  // em diagnostico; so nao pertencem a tela do dia a dia, que existe para
  // responder "o servidor esta no ar?" e nao para medir memoria.
  //
  // O heap NAO se perdeu: ele continua saindo na serial a cada ciclo, em
  // "Verificando o <alvo> (heap livre: N bytes)...". O MAC do ESP32
  // continua no banner de boot, que e onde alguem procura quando vai criar
  // reserva de DHCP no roteador.
  //
  // PARA REATIVAR: troque os dois snprintf acima por este bloco.
  //
  //   snprintf(buf, sizeof(buf),
  //            "<tr><td>Ligado ha</td><td>%s</td></tr>"
  //            "<tr><td>Heap livre</td><td>%u B</td></tr>"
  //            "<tr><td>Minimo desde o boot</td><td>%u B</td></tr>",
  //            t1, (unsigned)ESP.getFreeHeap(), (unsigned)ESP.getMinFreeHeap());
  //   enviarHtml(buf);
  //   snprintf(buf, sizeof(buf),
  //            "<tr><td>IP</td><td>%s</td></tr>"
  //            "<tr><td>MAC</td><td>%s</td></tr>",
  //            WiFi.localIP().toString().c_str(), WiFi.macAddress().c_str());
  //   enviarHtml(buf);
  //
  // E reative tambem a nota do rodape, logo abaixo dos reinicios.
  // ---- OCULTO NA PAGINA - fim -------------------------------------

  if (rtcReinicios == 0) {
    enviarHtml("<tr><td>Reinicios</td><td>nenhum desde a ultima queda de "
               "energia</td></tr></table>");
  } else {
    snprintf(buf, sizeof(buf),
             "<tr><td>Reinicios</td><td>%u desde a ultima queda de energia"
             "<br>ultimo: %s</td></tr></table>",
             (unsigned)rtcReinicios, rtcMotivo);
    enviarHtml(buf);
  }
  // A nota do rodape explicava o "minimo desde o boot", que saiu da pagina.
  // Sem a linha que ela explica, viraria legenda de figura ausente.
  // PARA REATIVAR, junto com o bloco acima:
  //   enviarHtml("<div class='nota'>O minimo e o pior momento de memoria livre "
  //              "desde que o aparelho ligou.</div>");

  enviarHtml("</body></html>");

  server.sendContent("", 0);   // encerra o chunked
}

// ---------------------------------------------------------------

void setup() {
  Serial.begin(115200);
  delay(500);

  Serial.println();
  Serial.println("=== Sentinela Wake-on-LAN ===");

  // Carimbo de versao. __DATE__ e __TIME__ sao substituidos pelo
  // pre-processador no momento em que ESTE arquivo e compilado - e so
  // entao. Uma compilacao incremental que nao recompile o main.cpp deixa
  // o carimbo antigo no binario novo, o que faria a placa mentir sobre a
  // propria idade justamente quando se esta tentando descobrir qual
  // firmware ela tem. Por isso o build de validacao do projeto e sempre
  // do zero: e o que garante que este carimbo diz a verdade.
  Serial.print("Firmware ");
  Serial.print(FIRMWARE_VERSAO);
  Serial.print(", compilado em ");
  Serial.print(__DATE__);
  Serial.print(" ");
  Serial.println(__TIME__);

  // Le o que sobreviveu ao ultimo reinicio. Lixo de power-on nao passa
  // pela palavra magica, e ai a contagem recomeca - que e o certo: queda
  // de energia nao e sintoma de defeito.
  if (rtcMagia != RTC_MAGIA) {
    rtcMagia     = RTC_MAGIA;
    rtcReinicios = 0;
    rtcMotivo[0] = '\0';
  } else if (rtcReinicios > 0) {
    Serial.print("Reinicios desde a ultima queda de energia: ");
    Serial.println(rtcReinicios);
    Serial.print("Motivo do ultimo: ");
    Serial.println(rtcMotivo);
    // Reinjeta no historico para o evento aparecer na pagina. Sem isso o
    // motivo morreria com a RAM que o proprio reinicio apagou.
    registrar("Reiniciou: %s", rtcMotivo);
  }

  // Antes de qualquer uso de rede ou de maquina: daqui em diante vale o que
  // esta em carga.config.
  carregarConfiguracao();

  const Maquina& primeiro = carga.config.maquinas[0];
  Serial.print("Alvo: ");
  Serial.print(primeiro.nome);
  Serial.print("  ");
  Serial.print(IPAddress(primeiro.ip));
  Serial.print("  ");
  imprimirMacAlvo(primeiro);
  Serial.println();
  Serial.print("Intervalo de monitoramento: ");
  Serial.print(INTERVALO_MONITORAMENTO_MS / 60000UL);
  Serial.println(" min");

  // MAC do proprio ESP32. Serve para criar reserva de DHCP no roteador e
  // para identificar o aparelho na lista de clientes - sem isso ele fica
  // como mais um dispositivo sem nome no meio dos outros.
  //
  // Funciona antes do WiFi.mode() abaixo: com o radio em WIFI_MODE_NULL o
  // core le o MAC direto do efuse, em vez de perguntar ao driver.
  Serial.print("MAC do ESP32: ");
  Serial.println(WiFi.macAddress());
  Serial.println();

  // Nao gravar as credenciais na NVS. O padrao do core e persistent(true),
  // o que faz cada WiFi.begin() ter a flash como destino de escrita. Aqui
  // isso nao serve para nada: SSID e senha vem da configuracao salva, que e
  // gravada so quando muda. Desligar elimina desgaste de flash no cenario em
  // que o roteador fica fora do ar e o dispositivo reinicia a cada ~3min10s
  // indefinidamente (ver garantirWiFi).
  //
  // A senha, porem, ESTA na nvs, em texto claro: e a configuracao salva. Quem
  // tem a placa na mao ja a lia no binario; agora le nos dois lugares.
  //
  // A ORDEM IMPORTA e nao e obvia: persistent() apenas grava uma flag
  // interna (_persistent). Quem age sobre ela e wifiLowLevelInit(), que
  // so chama esp_wifi_set_storage(WIFI_STORAGE_RAM) se a flag estiver
  // false - e roda UMA UNICA VEZ, protegida por lowLevelInitDone.
  // Como WiFi.mode() dispara esse init, chamar persistent(false) depois
  // do mode() nao tem efeito nenhum: o storage ja ficou em NVS e nao ha
  // segunda chance. Por isso esta linha vem antes do mode() abaixo.
  WiFi.persistent(false);

  WiFi.mode(WIFI_STA);   // explicito: nunca subir como access point
  WiFi.setAutoReconnect(true);

  // A rota vem antes do garantirWiFi() porque e ele que chama
  // server.begin() no fim. Registrando depois, o servidor passaria alguns
  // milissegundos escutando sem rota nenhuma.
  server.on("/", paginaStatus);

  // O boot e registrado ANTES do garantirWiFi(), e nao depois, para o
  // historico sair na ordem em que as coisas de fato aconteceram. Com o
  // registro depois, a pagina de um aparelho recem-ligado mostrava o boot
  // como evento mais recente, acima da conexao de Wi-Fi que na verdade
  // veio dele - a lista e exibida do mais novo para o mais antigo, entao
  // a ordem de gravacao e a ordem lida de baixo para cima.
  registrar("Boot do ESP32");

  garantirWiFi();

  // Estado inicial de cada maquina vigiada.
  //
  // O intervalo da estreia e i * ESCALONAMENTO_INICIAL_MS: a primeira
  // entra com zero, ou seja, e verificada na primeira passagem do laco -
  // mesmo comportamento da v1.0, que pingava logo depois do setup. As
  // seguintes estreiam defasadas, para que N maquinas nao disputem a
  // primeira verificacao no mesmo instante.
  const unsigned long agora = millis();
  for (int i = 0; i < carga.config.total; i++) {
    vigilancia[i].estado            = DESCONHECIDO;
    vigilancia[i].estadoDesde       = agora;
    vigilancia[i].ultimaVerificacao = agora;
    vigilancia[i].intervalo         = (unsigned long)i * ESCALONAMENTO_INICIAL_MS;
    vigilancia[i].tentativasWol     = 0;
    vigilancia[i].wolTotal          = 0;
  }

  // O endereco da pagina so e impresso aqui, depois da rede existir, e
  // sai de WiFi.localIP() e nao da constante. Antes esta linha ficava la
  // em cima, no bloco anterior a conexao, imprimindo SECRET_ESP32_IP:
  // era verdade com o IP fixo ativo e mentira com ele comentado, porque
  // anunciava um endereco em que a pagina nao responderia. localIP() vale
  // nos dois modos.
  Serial.print("Pagina de status: http://");
  Serial.println(WiFi.localIP());

  // Segunda chamada de proposito - garantirWiFi() ja subiu o servidor no
  // fim, e no boot ele sempre passa por aquele caminho. Nao custa nada:
  // WebServer::begin() comeca fechando o que estiver aberto, entao o
  // efeito e fechar e reabrir o mesmo socket de escuta, sem vazar
  // descritor. Fica como rede de seguranca: se algum dia o garantirWiFi()
  // mudar e deixar de subir o servidor, a pagina continua respondendo, e
  // a falha nao aparece meses depois no dia em que alguem precisar dela.
  server.begin();
}

// Uma verificacao completa de UMA maquina: pinga, reage, e agenda a
// proxima. Nao espera o intervalo - quem espera e o laco.
//
// A unica espera que sobrou aqui dentro e a do proprio ping, que continua
// bloqueando por ate ~4,5 s e atende a pagina por dentro (ver
// alvoResponde). A espera pos-WoL, que na v1.0 prendia o laco por 90 s,
// virou agendamento.
void verificarAlvo(const Maquina& alvo, Vigilancia& v) {
  // O heap livre entra no log de cada ciclo como termometro de
  // fragmentacao, nao de vazamento.
  //
  // Criar e destruir uma sessao de ping a cada 5 min, para sempre (~105
  // mil por ano), ja levantou a duvida de vazamento. Ela esta encerrada.
  // O fonte e publico, em components/lwip/apps/ping/ping_sock.c no
  // repositorio espressif/esp-idf, e mostra que esp_ping_delete_session()
  // apenas marca a sessao para encerrar. Quem libera e a task interna do
  // ping, que devolve memoria, buffer do pacote, socket e a si mesma em
  // ate ~1 s. Contra 5 min ate a proxima verificacao, nao vaza.
  Serial.print("Verificando o ");
  Serial.print(alvo.nome);
  Serial.print(" (heap livre: ");
  Serial.print(ESP.getFreeHeap());
  Serial.print(" bytes)... ");

  if (alvoResponde(alvo)) {
    if (v.estado != ONLINE) {
      Serial.println("ONLINE.");
      if (v.estado == OFFLINE) {
        Serial.print("Subiu depois de ");
        Serial.print(v.tentativasWol);
        Serial.println(" tentativa(s) de Wake-on-LAN.");
        registrar(FMT_ALVO_SUBIU, alvo.nome, v.tentativasWol);
      } else {
        registrar(FMT_ALVO_JA_ESTAVA, alvo.nome);
      }
      v.estado = ONLINE;
      v.estadoDesde = millis();
      v.tentativasWol = 0;
    } else {
      // Nao registra: o tique de rotina esgotaria o historico em 100 min.
      Serial.println("continua online.");
    }

    v.intervalo = INTERVALO_MONITORAMENTO_MS;
    // O relogio parte DAQUI, o mesmo ponto em que a v1.0 chamava
    // esperar(). Marcar no inicio da funcao encurtaria o ciclo pela
    // duracao do ping.
    v.ultimaVerificacao = millis();
    return;
  }

  // Nao respondeu: tratar como desligado e acordar.
  Serial.println("SEM RESPOSTA.");
  if (v.estado != OFFLINE) {
    registrar(FMT_ALVO_SEM_RESPOSTA, alvo.nome);
    v.estadoDesde = millis();
  }
  v.estado = OFFLINE;
  v.tentativasWol++;
  v.wolTotal++;

  Serial.print("Enviando Wake-on-LAN (tentativa ");
  Serial.print(v.tentativasWol);
  Serial.print(") para ");
  imprimirMacAlvo(alvo);
  Serial.println();

  const int enviados = acordarAlvo(alvo);
  if (enviados == 0) {
    Serial.println("  [erro] nenhum magic packet saiu. Problema de rede no ESP32.");
    registrar("ERRO: nenhum magic packet saiu (tentativa %d)", v.tentativasWol);
  } else {
    registrar("WoL enviado - tentativa %d, %d/%d pacotes", v.tentativasWol, enviados, REPETICOES);
    Serial.print("  ");
    Serial.print(enviados);
    Serial.print("/");
    Serial.print(REPETICOES);
    Serial.println(" pacotes enviados.");
  }

  // Nas primeiras tentativas espera so o tempo de boot; depois disso
  // espaca, presumindo que o alvo esta fora da tomada. Nunca desiste.
  //
  // O tempo de boot vem da entrada da maquina na lista, em segundos.
  const unsigned long espera =
      (v.tentativasWol <= TENTATIVAS_RAPIDAS)
          ? (unsigned long)alvo.bootSegundos * 1000UL
          : INTERVALO_RETENTATIVA_MS;

  v.intervalo = espera;

  Serial.print("Aguardando ");
  Serial.print(espera / 1000UL);
  Serial.println("s antes de verificar de novo.");

  // ESTA ESPERA NAO BLOQUEIA MAIS. Na v1.0 havia um esperar(espera) aqui,
  // e o laco ficava preso 90 s por maquina. Agora so agenda: o laco volta
  // a rodar, atende a pagina e, quando a hora chegar, entra de novo.
  v.ultimaVerificacao = millis();
}

void loop() {
  // Reinicio periodico de higiene. E defesa cega, nao diagnostico: serve
  // contra degradacao que este codigo nao tem como perceber sozinho.
  //
  // Dois casos motivam. O primeiro e fragmentacao de heap - o total livre
  // pode continuar alto enquanto nao existe mais nenhum bloco contiguo
  // grande, e nao ha como checar isso de dentro com confianca. O segundo,
  // mais grave, e a pilha de Wi-Fi entrar num estado em que reporta
  // WL_CONNECTED sem trafego real passar: o ping falha honestamente, a
  // sentinela conclui "alvo desligado" e passa a mandar Wake-on-LAN
  // para sempre num servidor que esta ligado o tempo todo.
  //
  // Nao ha condicao de estado aqui de proposito - reinicia mesmo com o
  // alvo offline no meio das tentativas. Depois do boot o primeiro
  // ciclo pinga em ~30 s, atraso irrelevante contra o intervalo de
  // retentativa de 5 min. Condicionar so criaria um caminho em que o
  // aparelho degradado nunca se recupera justamente por estar ocupado.
  if (millis() > REINICIO_PERIODICO_MS) {
    // O intervalo sai da constante, nunca escrito a mao. Antes as duas
    // mensagens traziam "24h" no literal, e mudar REINICIO_PERIODICO_MS
    // fazia as duas mentirem sem emitir erro - conferido na placa com a
    // constante em 3 min e os textos ainda dizendo 24h. O motivo e o pior
    // caso dos dois: ele vai para a RTC RAM, de la para o historico e de
    // la para a pagina de status, entao a mentira sobrevive ao reinicio.
    //
    // Reusa formatarDuracao() de proposito, em vez de formatar aqui: um
    // segundo caminho de formatacao seria mais um lugar para divergir.
    // O preco e a frase ficar "1d 0h 0min" em vez de "24h" - esquisito,
    // e sempre verdadeiro.
    //
    // Os buffers: o teto do static_assert da constante e de 40 dias, e a
    // maior duracao possivel abaixo dele ("39d 23h 59min") produz motivo
    // de 45 caracteres, que cabe nos 48 de rtcMotivo.
    char quanto[24];
    formatarDuracao(quanto, sizeof(quanto), REINICIO_PERIODICO_MS);

    Serial.print("Reinicio periodico de higiene (");
    Serial.print(quanto);
    Serial.println(" de funcionamento).");

    char motivo[48];
    snprintf(motivo, sizeof(motivo), "reinicio periodico de higiene (%s)", quanto);
    reiniciar(motivo);
  }

  // Fica no topo do laco, e nao so antes de uma verificacao: a chamada
  // custa um WiFi.status() quando ja esta conectado, e sai na primeira
  // linha. O efeito colateral e desejado e vale registrar porque e uma
  // DIFERENCA em relacao a v1.0: la o laco so passava por aqui a cada
  // ciclo de 5 min, entao uma queda de Wi-Fi podia levar ate esse tempo
  // para ser percebida. Agora e percebida em ate PAUSA_DO_LACO_MS.
  garantirWiFi();

  // A pagina e atendida em TODA passagem do laco, e nao so nas frestas
  // entre esperas. Ate a v1.0 o laco ficava parado dentro de esperar()
  // por ate 5 minutos, e quem sustentava a pagina era o atenderWeb()
  // chamado de dentro daquela espera. Agora a espera nao existe mais: o
  // laco passa aqui a cada PAUSA_DO_LACO_MS.
  atenderWeb();

  // O ESCALONADOR.
  //
  // Procura a primeira maquina cuja hora chegou e cuida de UMA por
  // passagem. Uma so porque a verificacao bloqueia pelo tempo do ping
  // (ate ~4,5 s): atender duas de enfiada dobraria esse tempo com a
  // pagina esperando, sem nenhum ganho - a segunda sera atendida na
  // passagem seguinte, 50 ms depois.
  //
  // A COMPARACAO E POR SUBTRACAO, e isso nao e preferencia de estilo.
  //
  // Guardar QUANDO FOI a ultima verificacao e perguntar
  // "(agora - ultima) >= intervalo" sobrevive ao estouro de millis(): a
  // subtracao em unsigned long de 32 bits da o intervalo decorrido
  // correto mesmo quando o contador da a volta, aos ~49,7 dias.
  //
  // A forma tentadora - guardar o INSTANTE DA PROXIMA verificacao e
  // testar "agora >= proxima" - quebra exatamente ali: perto do estouro,
  // "proxima" e calculado como um numero enorme, millis() volta a zero, e
  // a condicao fica falsa por ~49 dias. O firmware nao verificaria nada
  // nesse periodo, sem emitir uma unica mensagem - a pior especie de
  // defeito, porque o aparelho continua parecendo vivo.
  //
  // O reinicio periodico de 24 h faz esse estouro nunca acontecer na
  // pratica, mas isso e coincidencia de configuracao e nao garantia: o
  // static_assert de REINICIO_PERIODICO_MS permite ate 40 dias. Quem
  // levar a constante para perto do teto herdaria o defeito de brinde.
  const unsigned long agora = millis();
  for (int i = 0; i < carga.config.total; i++) {
    if (agora - vigilancia[i].ultimaVerificacao >= vigilancia[i].intervalo) {
      verificarAlvo(carga.config.maquinas[i], vigilancia[i]);
      break;
    }
  }

  delay(PAUSA_DO_LACO_MS);
}
