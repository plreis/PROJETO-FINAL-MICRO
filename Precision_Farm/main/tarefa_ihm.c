/*
 * =============================================================================
 *  tarefa_ihm.c — Interface Homem-Máquina: 3 botões + LCD 16x2
 * =============================================================================
 *
 *  tarefa_botoes (10 ms): filtra o repique, junta os botões apertados ao mesmo
 *  tempo em um código de 3 bits e envia um evento para fila_botoes quando são
 *  soltos.
 *
 *      código  botões             ação
 *      000     nenhum             repouso
 *      001     MENU               entra no menu / próximo item
 *      010     −                  diminui o valor / página anterior
 *      100     +                  aumenta o valor / próxima página
 *      011     MENU e −           item anterior do menu
 *      101     MENU e +           salva e volta à tela principal
 *      110     − e +              rega manual (um pulso)
 *      111     os três por 3 s    restaura os valores de fábrica
 *
 *  tarefa_ihm (50 ms): trata os eventos, mantém o menu e desenha a tela.
 *  Só envia ao LCD as linhas que mudaram.
 * =============================================================================
 */
#include <stdio.h>
#include <string.h>

#include "projeto.h"

#define GRAU "\xDF"   // caractere de grau na tabela do HD44780 (ROM A00)

// =============================================================================
// BOTÕES
// =============================================================================
#define BOTAO_LEITURAS_ESTAVEIS   3     // 3 x 10 ms iguais = fim do repique
#define BOTAO_INICIO_REPETICAO    50    // segurar + ou − por 500 ms repete...
#define BOTAO_INTERVALO_REPETICAO 15    // ...a cada 150 ms
#define BOTAO_TEMPO_RESTAURAR     300   // três botões por 3 s

static uint8_t ler_botoes(void)
{
    uint8_t combinacao = 0;
    // Os botões fecham para o GND: pressionado = nível 0.
    if (gpio_get_level(PINO_BOTAO_MENU) == 0)  combinacao |= BOTAO_MENU;
    if (gpio_get_level(PINO_BOTAO_MENOS) == 0) combinacao |= BOTAO_MENOS;
    if (gpio_get_level(PINO_BOTAO_MAIS) == 0)  combinacao |= BOTAO_MAIS;
    return combinacao;
}

static void enviar_evento(uint8_t combinacao)
{
    const evento_botao_t evento = { .combinacao = combinacao };
    xQueueSend(fila_botoes, &evento, 0);
}

void tarefa_botoes(void *parametro)
{
    const gpio_config_t botoes = {
        .pin_bit_mask = (1ULL << PINO_BOTAO_MENU) | (1ULL << PINO_BOTAO_MENOS) |
                        (1ULL << PINO_BOTAO_MAIS),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,     // resistor interno: solto = nível 1
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&botoes));

    uint8_t  leitura_anterior  = 0;
    int      leituras_iguais   = 0;
    uint8_t  combinacao        = 0;      // todos os botões apertados neste toque
    uint32_t tempo_pressionado = 0;      // em múltiplos de 10 ms
    bool     evento_ja_enviado = false;

    while (1) {
        base_tempo_aguardar();           // acorda a cada 10 ms

        // 1) Filtro de repique: a leitura precisa ficar igual por 30 ms.
        const uint8_t agora = ler_botoes();
        if (agora != leitura_anterior) {
            leitura_anterior = agora;
            leituras_iguais = 0;
            continue;
        }
        if (leituras_iguais < BOTAO_LEITURAS_ESTAVEIS) {
            leituras_iguais++;
            continue;
        }

        // 2) Combinação: acumula enquanto houver botão apertado.
        if (agora != 0) {
            combinacao |= agora;
            tempo_pressionado++;

            // Segurar só + ou só − repete o comando, para ajustar valores rápido.
            const bool sozinho = (combinacao == BOTAO_MAIS || combinacao == BOTAO_MENOS);
            if (sozinho && tempo_pressionado >= BOTAO_INICIO_REPETICAO &&
                (tempo_pressionado - BOTAO_INICIO_REPETICAO) % BOTAO_INTERVALO_REPETICAO == 0) {
                enviar_evento(combinacao);
                evento_ja_enviado = true;
            }

            // Restaurar padrões exige segurar os três por 3 s (evita acidente).
            if (combinacao == BOTOES_TODOS && tempo_pressionado == BOTAO_TEMPO_RESTAURAR) {
                enviar_evento(BOTOES_TODOS);
                evento_ja_enviado = true;
            }
        } else if (combinacao != 0) {
            // 3) Todos soltos: envia a combinação (se ainda não foi enviada).
            if (!evento_ja_enviado && combinacao != BOTOES_TODOS) {
                enviar_evento(combinacao);
            }
            combinacao = 0;
            tempo_pressionado = 0;
            evento_ja_enviado = false;
        }
    }
}

// =============================================================================
// MENU DE CONFIGURAÇÃO (tabela)
// =============================================================================
typedef enum {
    ITEM_NUMERO,            // valor numérico com mínimo, máximo e passo
    ITEM_MODO,              // AUTO / DESLIGADO / LIGADO
    ITEM_SIM_NAO,
    ITEM_CALIBRACAO,        // + captura a leitura atual, − volta ao padrão
    ITEM_REINICIAR_CICLO,   // + reinicia o ciclo de luz
} tipo_item_t;

typedef struct {
    const char *titulo;     // linha 1 do LCD (até 16 caracteres)
    tipo_item_t tipo;
    int16_t    *campo;      // campo da configuração editado por este item
    int16_t     minimo;
    int16_t     maximo;
    int16_t     passo;
    const char *unidade;
    int16_t     padrao;     // usado pela calibração
} item_menu_t;

// Cópia da configuração que o usuário está editando. A cada alteração ela é
// publicada em fila_configuracao e passa a valer imediatamente.
static configuracao_t cfg;

static const item_menu_t MENU[] = {
    { "Rega liga abaixo", ITEM_NUMERO, &cfg.rega_liga_pct,      5,   90,  1, "%"      , 0 },
    { "Rega para acima",  ITEM_NUMERO, &cfg.rega_desliga_pct,   10,  100, 1, "%"      , 0 },
    { "Potencia bomba",   ITEM_NUMERO, &cfg.bomba_potencia_pct, 10,  BOMBA_POTENCIA_LIMITE_PCT, 5, "%", 0 },
    { "Pulso de rega",    ITEM_NUMERO, &cfg.rega_pulso_s,       1,   120, 1, "s"      , 0 },
    { "Pausa infiltrar",  ITEM_NUMERO, &cfg.rega_pausa_s,       5,   900, 5, "s"      , 0 },
    { "Vazao bomba 100%", ITEM_NUMERO, &cfg.bomba_vazao_ml_min, 1,  2000, 1, "mL/min" , 0 },
    { "Exaustor liga >",  ITEM_NUMERO, &cfg.exaustor_liga_c,    15,  50,  1, GRAU "C" , 0 },
    { "Exaustor desl. <", ITEM_NUMERO, &cfg.exaustor_desliga_c, 10,  49,  1, GRAU "C" , 0 },
    { "Luz horas/dia",    ITEM_NUMERO, &cfg.luz_horas,          0,   24,  1, "h"      , 0 },
    { "Modo bomba",       ITEM_MODO,   &cfg.modo_bomba,         0,   1,   1, ""       , 0 },
    { "Modo exaustor",    ITEM_MODO,   &cfg.modo_exaustor,      0,   2,   1, ""       , 0 },
    { "Modo luz",         ITEM_MODO,   &cfg.modo_luz,           0,   2,   1, ""       , 0 },
    { "Calib. solo seco", ITEM_CALIBRACAO, &cfg.solo_adc_seco,    0, 4095, 1, "", SOLO_ADC_SECO_PADRAO },
    { "Calib. molhado",   ITEM_CALIBRACAO, &cfg.solo_adc_molhado, 0, 4095, 1, "", SOLO_ADC_MOLHADO_PADRAO },
    { "Demonstracao",     ITEM_SIM_NAO, &cfg.demonstracao,      0,   1,   1, ""       , 0 },
    { "Reiniciar ciclo",  ITEM_REINICIAR_CICLO, NULL,           0,   0,   0, ""       , 0 },
};
#define TOTAL_ITENS ((int)(sizeof(MENU) / sizeof(MENU[0])))

static const char *const TEXTO_MODO[] = { "AUTO", "DESLIGADO", "LIGADO" };

// =============================================================================
// ESTADO DA IHM
// =============================================================================
#define TELAS_PRINCIPAIS         6
#define IHM_TIQUES_POR_SEGUNDO   (1000 / PERIODO_IHM_MS)          // 20
#define IHM_SAIR_MENU_TIQUES     (30 * IHM_TIQUES_POR_SEGUNDO)    // 30 s sem tecla
#define IHM_ROTACAO_INICIO       (20 * IHM_TIQUES_POR_SEGUNDO)    // gira as telas após 20 s
#define IHM_ROTACAO_PERIODO      (4 * IHM_TIQUES_POR_SEGUNDO)     // uma tela a cada 4 s
#define IHM_MENSAGEM_TIQUES      (2 * IHM_TIQUES_POR_SEGUNDO)     // aviso fica 2 s

typedef struct {
    bool     no_menu;
    int      item;                  // item do menu em edição
    int      pagina;                // página da tela principal
    bool     alterada;              // há mudanças ainda não gravadas na flash
    uint32_t tiques_sem_tecla;
    uint32_t tiques_mensagem;
    char     mensagem[2][LCD_COLUNAS + 1];
} ihm_t;

static ihm_t ihm;

static void mostrar_mensagem(const char *linha1, const char *linha2)
{
    snprintf(ihm.mensagem[0], sizeof(ihm.mensagem[0]), "%s", linha1);
    snprintf(ihm.mensagem[1], sizeof(ihm.mensagem[1]), "%s", linha2);
    ihm.tiques_mensagem = IHM_MENSAGEM_TIQUES;
}

static void publicar_configuracao(void)
{
    configuracao_corrigir(&cfg);
    xQueueOverwrite(fila_configuracao, &cfg);
    ihm.alterada = true;
}

static void sair_do_menu(void)
{
    ihm.no_menu = false;
    ihm.pagina = 0;
    if (ihm.alterada) {
        configuracao_salvar(&cfg);
        ihm.alterada = false;
        mostrar_mensagem("Configuracao", "salva na memoria");
    }
}

static void enviar_comando(comando_t comando)
{
    xQueueSend(fila_comandos, &comando, 0);
}

// Altera o item atual do menu. direcao = +1 (botão +) ou -1 (botão −).
static void alterar_item(int direcao)
{
    const item_menu_t *item = &MENU[ihm.item];

    switch (item->tipo) {
    case ITEM_NUMERO:
    case ITEM_MODO:
    case ITEM_SIM_NAO: {
        int valor = *item->campo + direcao * item->passo;
        if (valor < item->minimo) valor = item->minimo;
        if (valor > item->maximo) valor = item->maximo;
        *item->campo = (int16_t)valor;
        publicar_configuracao();
        break;
    }
    case ITEM_CALIBRACAO:
        if (direcao > 0) {
            leitura_solo_t solo;
            xQueuePeek(fila_solo, &solo, 0);
            *item->campo = (int16_t)solo.adc_media;     // captura a leitura atual
        } else {
            *item->campo = item->padrao;                // volta ao valor de bancada
        }
        publicar_configuracao();
        break;
    case ITEM_REINICIAR_CICLO:
        if (direcao > 0) {
            enviar_comando(COMANDO_REINICIAR_CICLO_LUZ);
            mostrar_mensagem("Ciclo de luz", "reiniciado");
        }
        break;
    }
}

static void tratar_evento(uint8_t combinacao)
{
    ihm.tiques_sem_tecla = 0;
    ihm.tiques_mensagem = 0;

    switch (combinacao) {
    case BOTAO_MENU:
        if (!ihm.no_menu) {
            ihm.no_menu = true;
            ihm.item = 0;
        } else if (ihm.item < TOTAL_ITENS - 1) {
            ihm.item++;
        } else {
            sair_do_menu();                     // passou do último item
        }
        break;

    case BOTAO_MENOS:
        if (ihm.no_menu) alterar_item(-1);
        else ihm.pagina = (ihm.pagina + TELAS_PRINCIPAIS - 1) % TELAS_PRINCIPAIS;
        break;

    case BOTAO_MAIS:
        if (ihm.no_menu) alterar_item(+1);
        else ihm.pagina = (ihm.pagina + 1) % TELAS_PRINCIPAIS;
        break;

    case BOTAO_MENU | BOTAO_MENOS:
        if (ihm.no_menu) ihm.item = (ihm.item + TOTAL_ITENS - 1) % TOTAL_ITENS;
        break;

    case BOTAO_MENU | BOTAO_MAIS:
        if (ihm.no_menu) sair_do_menu();
        break;

    case BOTAO_MENOS | BOTAO_MAIS:
        enviar_comando(COMANDO_REGA_MANUAL);
        mostrar_mensagem("Rega manual", "um pulso agora");
        break;

    case BOTOES_TODOS:
        configuracao_padrao(&cfg);
        xQueueOverwrite(fila_configuracao, &cfg);
        configuracao_salvar(&cfg);
        ihm.alterada = false;
        ihm.no_menu = false;
        mostrar_mensagem("Valores fabrica", "restaurados");
        break;
    }
}

// =============================================================================
// DESENHO DAS TELAS
// =============================================================================
static const char *texto_rega(estado_rega_t estado)
{
    switch (estado) {
    case REGA_REGANDO:     return "REGANDO";
    case REGA_INFILTRANDO: return "PAUSA";
    case REGA_BLOQUEADA:   return "BLOQUEADA";
    default:               return "AGUARDA";
    }
}

static const char *nome_fotoperiodo(int horas)
{
    if (horas == 18) return "VEGA";
    if (horas == 12) return "FLORA";
    return "";
}

static void desenhar_principal(char *l1, char *l2, size_t n)
{
    leitura_solo_t        solo;
    leitura_temperatura_t temperatura;
    estado_atuadores_t    estado;
    xQueuePeek(fila_solo, &solo, 0);
    xQueuePeek(fila_temperatura, &temperatura, 0);
    xQueuePeek(fila_estado, &estado, 0);

    char texto_solo[16] = "--%";
    char texto_temp[16] = "--";
    if (solo.valida)        snprintf(texto_solo, sizeof(texto_solo), "%d%%", (int)(solo.umidade_pct + 0.5f));
    if (temperatura.valida) snprintf(texto_temp, sizeof(texto_temp), "%d", (int)(temperatura.celsius + (temperatura.celsius >= 0 ? 0.5f : -0.5f)));

    switch (ihm.pagina) {
    case 0:   // resumo
        snprintf(l1, n, "Solo %-4s T %s" GRAU "C", texto_solo, texto_temp);
        // R = rega (bomba), E = exaustor, L = luz. "--" = desligado.
        snprintf(l2, n, "R:%s E:%s L:%s", estado.bomba_pct ? "ON" : "--",
                 estado.exaustor_ligado ? "ON" : "--", estado.luz_ligada ? "ON" : "--");
        break;

    case 1:   // rega
        if (estado.estado_rega == REGA_REGANDO && estado.rega_manual) {
            snprintf(l1, n, "Rega: MANUAL");
        } else if (estado.estado_rega == REGA_AGUARDANDO && !solo.valida) {
            snprintf(l1, n, "Rega: SEM SONDA");
        } else if (estado.estado_rega == REGA_AGUARDANDO && cfg.modo_bomba == MODO_DESLIGADO) {
            snprintf(l1, n, "Rega: DESLIGADA");
        } else {
            snprintf(l1, n, "Rega: %s", texto_rega(estado.estado_rega));
        }
        if (estado.estado_rega == REGA_REGANDO || estado.estado_rega == REGA_INFILTRANDO) {
            snprintf(l2, n, "faltam %us", estado.rega_segundos);
        } else if (estado.estado_rega == REGA_BLOQUEADA) {
            snprintf(l2, n, "- e + libera");
        } else {
            snprintf(l2, n, "Liga<%d Para>%d", cfg.rega_liga_pct, cfg.rega_desliga_pct);
        }
        break;

    case 2:   // luz
        if (nome_fotoperiodo(cfg.luz_horas)[0] != '\0') {
            snprintf(l1, n, "Luz %-3s %s", estado.luz_ligada ? "ON" : "OFF", nome_fotoperiodo(cfg.luz_horas));
        } else {
            snprintf(l1, n, "Luz %-3s %dh/dia", estado.luz_ligada ? "ON" : "OFF", cfg.luz_horas);
        }
        if (cfg.modo_luz != MODO_AUTOMATICO) {
            snprintf(l2, n, "Modo manual");
        } else if (cfg.luz_horas == 0 || cfg.luz_horas == 24) {
            snprintf(l2, n, "Sem troca");
        } else {
            snprintf(l2, n, "%s em %02u:%02u", estado.luz_ligada ? "Apaga" : "Acende",
                     estado.luz_minutos_para_trocar / 60, estado.luz_minutos_para_trocar % 60);
        }
        break;

    case 3:   // exaustão
        snprintf(l1, n, "Exaustor %s", estado.exaustor_ligado ? "ON" : "OFF");
        if (cfg.modo_exaustor != MODO_AUTOMATICO) {
            snprintf(l2, n, "Modo manual");
        } else if (!temperatura.valida) {
            snprintf(l2, n, "Sem sensor: ON");
        } else {
            snprintf(l2, n, "Liga>%d Desl<%d", cfg.exaustor_liga_c, cfg.exaustor_desliga_c);
        }
        break;

    case 4:   // água aplicada
        snprintf(l1, n, "Agua aplicada");
        snprintf(l2, n, "~%d mL (estim.)", (int)(estado.agua_ml + 0.5f));
        break;

    default:  // diagnóstico
        snprintf(l1, n, "ADC solo %d", solo.adc_media);
        snprintf(l2, n, "Sensor %s",
                 temperatura.modelo == SENSOR_DS1821  ? "DS1821" :
                 temperatura.modelo == SENSOR_DS18B20 ? "DS18B20" : "AUSENTE");
        break;
    }
}

static void desenhar_menu(char *l1, char *l2, size_t n)
{
    const item_menu_t *item = &MENU[ihm.item];
    char valor[24] = "";

    switch (item->tipo) {
    case ITEM_NUMERO:
        if (item->campo == &cfg.luz_horas) {
            snprintf(valor, sizeof(valor), "%d h %s", cfg.luz_horas, nome_fotoperiodo(cfg.luz_horas));
        } else {
            snprintf(valor, sizeof(valor), "%d %s", *item->campo, item->unidade);
        }
        break;
    case ITEM_MODO:
        snprintf(valor, sizeof(valor), "%s", TEXTO_MODO[*item->campo]);
        break;
    case ITEM_SIM_NAO:
        snprintf(valor, sizeof(valor), "%s", *item->campo ? "SIM 1h=10s" : "NAO");
        break;
    case ITEM_CALIBRACAO: {
        leitura_solo_t solo;
        xQueuePeek(fila_solo, &solo, 0);
        snprintf(valor, sizeof(valor), "%d[%d]", solo.adc_media, *item->campo);   // atual[gravado]
        break;
    }
    case ITEM_REINICIAR_CICLO:
        snprintf(valor, sizeof(valor), "+ = agora");
        break;
    }

    snprintf(l1, n, "%s", item->titulo);
    snprintf(l2, n, "%-11.11s%2d/%d", valor, ihm.item + 1, TOTAL_ITENS);
}

// =============================================================================
// TAREFA
// =============================================================================
void tarefa_ihm(void *parametro)
{
    xQueuePeek(fila_configuracao, &cfg, 0);

    char anterior[2][LCD_COLUNAS + 1] = { "", "" };
    lcd_escrever_linha(0, "Cultivo ESP32");
    lcd_escrever_linha(1, "Iniciando...");

    while (1) {
        base_tempo_aguardar();                       // acorda a cada 50 ms

        // 1) Eventos dos botões
        evento_botao_t evento;
        while (xQueueReceive(fila_botoes, &evento, 0) == pdTRUE) {
            tratar_evento(evento.combinacao);
        }

        // 2) Temporizações da interface
        ihm.tiques_sem_tecla++;
        if (ihm.no_menu && ihm.tiques_sem_tecla >= IHM_SAIR_MENU_TIQUES) {
            sair_do_menu();                          // esqueceram o menu aberto
        }
        if (!ihm.no_menu && ihm.tiques_sem_tecla >= IHM_ROTACAO_INICIO &&
            (ihm.tiques_sem_tecla - IHM_ROTACAO_INICIO) % IHM_ROTACAO_PERIODO == 0) {
            ihm.pagina = (ihm.pagina + 1) % TELAS_PRINCIPAIS;   // painel informativo
        }

        // 3) Monta a tela (buffers maiores que 16: o excesso é cortado pelo driver)
        char linha[2][40];
        if (ihm.tiques_mensagem > 0) {
            ihm.tiques_mensagem--;
            snprintf(linha[0], sizeof(linha[0]), "%s", ihm.mensagem[0]);
            snprintf(linha[1], sizeof(linha[1]), "%s", ihm.mensagem[1]);
        } else if (ihm.no_menu) {
            desenhar_menu(linha[0], linha[1], sizeof(linha[0]));
        } else {
            desenhar_principal(linha[0], linha[1], sizeof(linha[0]));
        }

        // 4) Envia ao LCD somente o que mudou
        for (int i = 0; i < 2; i++) {
            linha[i][LCD_COLUNAS] = '\0';
            if (strcmp(linha[i], anterior[i]) != 0) {
                lcd_escrever_linha((uint8_t)i, linha[i]);
                strcpy(anterior[i], linha[i]);
            }
        }
    }
}
