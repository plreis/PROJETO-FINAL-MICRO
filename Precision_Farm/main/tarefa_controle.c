/*
 * =============================================================================
 *  tarefa_controle.c — Decisões de rega, exaustão e iluminação (a cada 100 ms)
 * =============================================================================
 *
 *  Entradas: fila_solo, fila_temperatura, fila_configuracao, fila_comandos
 *  Saídas:   PWM da bomba (GPIO25), relé R1 exaustor (GPIO26), relé R2 luz (GPIO23)
 *  Publica:  fila_estado (para o display e para a telemetria)
 *
 *  Esta é a ÚNICA tarefa que escreve nas saídas de potência.
 *
 *  REGA (máquina de estados por pulsos):
 *    AGUARDANDO ──umidade < limiar──► REGANDO ──pulso acabou──► INFILTRANDO ──pausa acabou──► AGUARDANDO
 *         ▲                              │                                              │
 *         └────umidade >= alvo───────────┘          4 pulsos sem a umidade subir ──► BLOQUEADA
 *    A pausa deixa a água se espalhar antes de medir de novo, o que evita encharcar.
 *    O bloqueio protege a bomba de rodar a seco (reservatório vazio) e o vaso de
 *    transbordar se a sonda sair da terra.
 *
 *  EXAUSTÃO (controle liga/desliga com histerese):
 *    liga quando T >= limite de ligar; desliga quando T <= limite de desligar.
 *    Sem sensor de temperatura, a exaustão fica LIGADA por segurança.
 *
 *  ILUMINAÇÃO (fotoperíodo):
 *    ciclo de 24 h que começa com a luz acesa; acesa nas primeiras N horas.
 *    18 h = fase vegetativa, 12 h = floração.
 * =============================================================================
 */
#include "driver/ledc.h"
#include "esp_log.h"
#include "projeto.h"

static const char *TAG = "controle";

#define DECIMOS_POR_SEGUNDO       10              // a tarefa roda a cada 100 ms
#define SEGUNDOS_POR_DIA          86400u
#define DEMONSTRACAO_FATOR        360u            // 1 s real = 360 s do ciclo (1 h = 10 s)
#define SALVAR_CICLO_A_CADA_S     600u            // grava a posição do ciclo a cada 10 min
#define REGA_GANHO_MINIMO_PCT     2.0f            // um pulso precisa subir pelo menos 2 %
#define REGA_PULSOS_SEM_EFEITO    4               // depois disso, bloqueia a rega
#define PARTIDA_DECIMOS           50              // 5 s para o DS1821 fazer a 1ª medição

// Contexto da máquina de estados da rega
typedef struct {
    estado_rega_t estado;
    uint32_t      decimos_restantes;     // tempo restante do pulso ou da pausa
    bool          manual;                // pulso pedido pelo usuário
    float         umidade_no_inicio;     // para avaliar se o pulso fez efeito
    int           pulsos_sem_efeito;
} rega_t;

// -----------------------------------------------------------------------------
// Configuração do hardware de saída
// -----------------------------------------------------------------------------
static void configurar_saidas(void)
{
    // Relés: o nível de repouso é gravado ANTES de o pino virar saída, para não
    // dar um pulso de acionamento na partida (módulo ativo em nível baixo).
    gpio_set_level(PINO_RELE_EXAUSTOR, RELE_NIVEL_DESLIGADO);
    gpio_set_level(PINO_RELE_LUZ, RELE_NIVEL_DESLIGADO);
    const gpio_config_t reles = {
        .pin_bit_mask = (1ULL << PINO_RELE_EXAUSTOR) | (1ULL << PINO_RELE_LUZ),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&reles));

    // Bomba: PWM do LEDC (timer 0, canal 0, 10 bits, 5 kHz), começando em 0 %.
    const ledc_timer_config_t temporizador = {
        .speed_mode      = LEDC_LOW_SPEED_MODE,
        .timer_num       = LEDC_TIMER_0,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .freq_hz         = BOMBA_PWM_FREQUENCIA_HZ,
        .clk_cfg         = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&temporizador));

    const ledc_channel_config_t canal = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel    = LEDC_CHANNEL_0,
        .timer_sel  = LEDC_TIMER_0,
        .intr_type  = LEDC_INTR_DISABLE,
        .gpio_num   = PINO_BOMBA_PWM,
        .duty       = 0,
        .hpoint     = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&canal));
}

static void aplicar_bomba(uint8_t potencia_pct)
{
    static int ultimo_duty = -1;
    int duty = (potencia_pct * BOMBA_PWM_MAXIMO) / 100;
    if (duty != ultimo_duty) {                   // só reprograma o LEDC quando muda
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
        ultimo_duty = duty;
    }
}

static void aplicar_rele(gpio_num_t pino, bool ligado)
{
    gpio_set_level(pino, ligado ? RELE_NIVEL_LIGADO : RELE_NIVEL_DESLIGADO);
}

static uint32_t subtrair_sem_negativo(uint32_t valor, uint32_t quanto)
{
    return (valor > quanto) ? valor - quanto : 0;
}

// -----------------------------------------------------------------------------
// REGA
// -----------------------------------------------------------------------------
static void iniciar_pulso(rega_t *rega, const configuracao_t *cfg, float umidade, bool manual)
{
    rega->estado            = REGA_REGANDO;
    rega->manual            = manual;
    rega->umidade_no_inicio = umidade;
    rega->decimos_restantes = (uint32_t)cfg->rega_pulso_s * DECIMOS_POR_SEGUNDO;
}

static void atualizar_rega(rega_t *rega, const configuracao_t *cfg,
                           const leitura_solo_t *solo, uint32_t decimos, bool pedido_manual)
{
    const bool automatico = (cfg->modo_bomba == MODO_AUTOMATICO) && solo->valida;

    // O pedido manual (botões − e + juntos) sempre inicia um pulso e libera o bloqueio.
    if (pedido_manual) {
        rega->pulsos_sem_efeito = 0;
        iniciar_pulso(rega, cfg, solo->umidade_pct, true);
        return;
    }

    switch (rega->estado) {
    case REGA_AGUARDANDO:
        if (automatico && solo->umidade_pct < cfg->rega_liga_pct) {
            iniciar_pulso(rega, cfg, solo->umidade_pct, false);
        }
        break;

    case REGA_REGANDO:
        rega->decimos_restantes = subtrair_sem_negativo(rega->decimos_restantes, decimos);

        if (!rega->manual) {
            if (!automatico) {                               // modo desligado ou sonda inválida
                rega->estado = REGA_AGUARDANDO;
                break;
            }
            if (solo->umidade_pct >= cfg->rega_desliga_pct) {  // chegou ao alvo
                rega->estado = REGA_AGUARDANDO;
                rega->pulsos_sem_efeito = 0;
                break;
            }
        }
        if (rega->decimos_restantes == 0) {                  // fim do pulso → pausa
            rega->estado = REGA_INFILTRANDO;
            rega->decimos_restantes = (uint32_t)cfg->rega_pausa_s * DECIMOS_POR_SEGUNDO;
        }
        break;

    case REGA_INFILTRANDO:
        rega->decimos_restantes = subtrair_sem_negativo(rega->decimos_restantes, decimos);
        if (rega->decimos_restantes > 0) {
            break;
        }
        // Fim da pausa: o pulso fez a umidade subir?
        if (solo->valida && solo->umidade_pct < rega->umidade_no_inicio + REGA_GANHO_MINIMO_PCT) {
            rega->pulsos_sem_efeito++;
        } else {
            rega->pulsos_sem_efeito = 0;
        }
        rega->manual = false;
        if (rega->pulsos_sem_efeito >= REGA_PULSOS_SEM_EFEITO) {
            ESP_LOGW(TAG, "Rega bloqueada: %d pulsos sem aumento de umidade", rega->pulsos_sem_efeito);
            rega->estado = REGA_BLOQUEADA;
        } else {
            rega->estado = REGA_AGUARDANDO;
        }
        break;

    case REGA_BLOQUEADA:
        // Só sai com um pulso manual (tratado no início da função).
        break;
    }
}

// -----------------------------------------------------------------------------
// EXAUSTÃO
// -----------------------------------------------------------------------------
static bool decidir_exaustor(bool ligado_agora, const configuracao_t *cfg,
                             const leitura_temperatura_t *temperatura, bool partindo)
{
    if (cfg->modo_exaustor == MODO_LIGADO)    return true;
    if (cfg->modo_exaustor == MODO_DESLIGADO) return false;

    if (!temperatura->valida) {
        // Nos primeiros 5 s o sensor ainda não mediu: fica desligado para o relé
        // não fechar a cada partida. Depois disso, sem medida = ventila por segurança.
        return partindo ? false : true;
    }
    if (temperatura->celsius >= cfg->exaustor_liga_c)    return true;
    if (temperatura->celsius <= cfg->exaustor_desliga_c) return false;
    return ligado_agora;                      // dentro da faixa de histerese: mantém
}

// -----------------------------------------------------------------------------
// ILUMINAÇÃO
// -----------------------------------------------------------------------------
static bool decidir_luz(const configuracao_t *cfg, uint32_t segundos_do_ciclo,
                        uint16_t *minutos_para_trocar)
{
    const uint32_t fim_da_luz = (uint32_t)cfg->luz_horas * 3600u;
    const bool fase_clara = segundos_do_ciclo < fim_da_luz;

    uint32_t restante = fase_clara ? (fim_da_luz - segundos_do_ciclo)
                                   : (SEGUNDOS_POR_DIA - segundos_do_ciclo);
    *minutos_para_trocar = (uint16_t)((restante + 59) / 60);

    if (cfg->modo_luz == MODO_LIGADO)    return true;
    if (cfg->modo_luz == MODO_DESLIGADO) return false;
    return fase_clara;
}

// -----------------------------------------------------------------------------
// Tarefa
// -----------------------------------------------------------------------------
void tarefa_controle(void *parametro)
{
    configurar_saidas();

    rega_t rega = { .estado = REGA_AGUARDANDO };
    estado_atuadores_t estado = { 0 };

    uint32_t segundos_do_ciclo   = ciclo_luz_carregar();   // continua de onde parou
    uint32_t decimos_acumulados  = 0;
    uint32_t segundos_sem_salvar = 0;
    uint32_t decimos_desde_partida = 0;

    ESP_LOGI(TAG, "Ciclo de luz retomado em %lu min", (unsigned long)(segundos_do_ciclo / 60));

    while (1) {
        // Quantos períodos de 100 ms passaram desde a última execução (normalmente 1).
        const uint32_t decimos = base_tempo_aguardar();

        configuracao_t        cfg;
        leitura_solo_t        solo;
        leitura_temperatura_t temperatura;
        xQueuePeek(fila_configuracao, &cfg, 0);
        xQueuePeek(fila_solo, &solo, 0);
        xQueuePeek(fila_temperatura, &temperatura, 0);

        // 1) Pedidos vindos do painel
        bool pedido_rega_manual = false;
        comando_t comando;
        while (xQueueReceive(fila_comandos, &comando, 0) == pdTRUE) {
            if (comando == COMANDO_REGA_MANUAL) {
                pedido_rega_manual = true;
            } else if (comando == COMANDO_REINICIAR_CICLO_LUZ) {
                segundos_do_ciclo = 0;
                ciclo_luz_salvar(segundos_do_ciclo);
            }
        }

        // 2) Relógio do fotoperíodo (em modo demonstração, 1 h do ciclo = 10 s)
        decimos_acumulados += decimos;
        while (decimos_acumulados >= DECIMOS_POR_SEGUNDO) {
            decimos_acumulados -= DECIMOS_POR_SEGUNDO;
            segundos_do_ciclo += cfg.demonstracao ? DEMONSTRACAO_FATOR : 1u;
            segundos_do_ciclo %= SEGUNDOS_POR_DIA;
            segundos_sem_salvar++;
        }
        if (segundos_sem_salvar >= SALVAR_CICLO_A_CADA_S) {
            segundos_sem_salvar = 0;
            ciclo_luz_salvar(segundos_do_ciclo);
        }

        // 3) Decisões
        atualizar_rega(&rega, &cfg, &solo, decimos, pedido_rega_manual);
        if (decimos_desde_partida < PARTIDA_DECIMOS) {
            decimos_desde_partida += decimos;
        }
        const bool partindo = decimos_desde_partida < PARTIDA_DECIMOS;
        estado.exaustor_ligado = decidir_exaustor(estado.exaustor_ligado, &cfg, &temperatura, partindo);
        estado.luz_ligada      = decidir_luz(&cfg, segundos_do_ciclo, &estado.luz_minutos_para_trocar);

        uint8_t potencia = 0;
        if (rega.estado == REGA_REGANDO) {
            potencia = (uint8_t)cfg.bomba_potencia_pct;
            if (potencia > BOMBA_POTENCIA_LIMITE_PCT) {
                potencia = BOMBA_POTENCIA_LIMITE_PCT;
            }
            // Volume estimado: vazão a 100 % x fração do PWM x tempo (mL/min → mL por 0,1 s)
            estado.agua_ml += cfg.bomba_vazao_ml_min * (potencia / 100.0f) * (decimos / 600.0f);
        }

        // 4) Saídas
        aplicar_bomba(potencia);
        aplicar_rele(PINO_RELE_EXAUSTOR, estado.exaustor_ligado);
        aplicar_rele(PINO_RELE_LUZ, estado.luz_ligada);

        // 5) Publica a situação para o display e a telemetria
        estado.estado_rega   = rega.estado;
        estado.rega_manual   = rega.manual;
        estado.rega_segundos = (uint16_t)((rega.decimos_restantes + 9) / DECIMOS_POR_SEGUNDO);
        estado.bomba_pct     = potencia;
        xQueueOverwrite(fila_estado, &estado);
    }
}
