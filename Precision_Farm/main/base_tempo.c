/*
 * =============================================================================
 *  base_tempo.c — Base de tempo única do sistema (GPTimer + interrupção)
 * =============================================================================
 *
 *  Um temporizador de hardware (GPTimer) gera uma interrupção a cada 200 us.
 *  Em cada interrupção:
 *    1. o driver do LCD avança um passo da sua máquina de estados;
 *    2. a cada 10 ms, cada tarefa agendada tem seu contador incrementado e,
 *       quando completa o seu período, recebe uma NOTIFICAÇÃO do FreeRTOS.
 *
 *  As tarefas ficam bloqueadas em base_tempo_aguardar() até a notificação chegar.
 *  Bloqueada, a tarefa não consome processador. Por isso o projeto não precisa de
 *  delay() nem de millis().
 * =============================================================================
 */
#include "driver/gptimer.h"
#include "projeto.h"

#define MAXIMO_TAREFAS_AGENDADAS 8
#define TIQUES_POR_RESOLUCAO     ((BASE_TEMPO_RESOLUCAO_MS * 1000) / BASE_TEMPO_PERIODO_US)  // 50

typedef struct {
    TaskHandle_t tarefa;    // quem será acordado
    uint16_t     periodo;   // em múltiplos de 10 ms
    uint16_t     contagem;  // múltiplos de 10 ms desde a última notificação
} agendamento_t;

static agendamento_t agenda[MAXIMO_TAREFAS_AGENDADAS];
static int           total_agendadas = 0;
static uint16_t      tiques_de_200us = 0;

// -----------------------------------------------------------------------------
// Rotina de interrupção: chamada pelo GPTimer a cada 200 us.
// Deve ser curta. Não imprime nada e não bloqueia.
// -----------------------------------------------------------------------------
static bool ao_estourar_temporizador(gptimer_handle_t temporizador,
                                     const gptimer_alarm_event_data_t *dados,
                                     void *contexto)
{
    BaseType_t acordar_tarefa = pdFALSE;

    // 1) O LCD é escrito meio byte por vez, comandado por esta interrupção.
    lcd_passo_da_interrupcao(&acordar_tarefa);

    // 2) Divisor de frequência: 50 x 200 us = 10 ms.
    tiques_de_200us++;
    if (tiques_de_200us >= TIQUES_POR_RESOLUCAO) {
        tiques_de_200us = 0;

        for (int i = 0; i < total_agendadas; i++) {
            agenda[i].contagem++;
            if (agenda[i].contagem >= agenda[i].periodo) {
                agenda[i].contagem = 0;
                // Incrementa o contador de notificações da tarefa e a desbloqueia.
                vTaskNotifyGiveFromISR(agenda[i].tarefa, &acordar_tarefa);
            }
        }
    }

    // true = trocar de contexto ao sair da interrupção (uma tarefa de maior
    // prioridade foi desbloqueada e deve rodar imediatamente).
    return acordar_tarefa == pdTRUE;
}

// -----------------------------------------------------------------------------
// Registra uma tarefa para ser acordada a cada "periodo_ms".
// Deve ser chamada antes de base_tempo_iniciar().
// -----------------------------------------------------------------------------
void base_tempo_agendar(TaskHandle_t tarefa, uint32_t periodo_ms)
{
    configASSERT(total_agendadas < MAXIMO_TAREFAS_AGENDADAS);
    configASSERT(periodo_ms >= BASE_TEMPO_RESOLUCAO_MS);

    agenda[total_agendadas].tarefa   = tarefa;
    agenda[total_agendadas].periodo  = (uint16_t)(periodo_ms / BASE_TEMPO_RESOLUCAO_MS);
    agenda[total_agendadas].contagem = 0;
    total_agendadas++;
}

// -----------------------------------------------------------------------------
// Configura e dispara o GPTimer: contador de 1 MHz com alarme a cada 200 contagens
// e recarga automática.
// -----------------------------------------------------------------------------
void base_tempo_iniciar(void)
{
    gptimer_handle_t temporizador = NULL;

    const gptimer_config_t configuracao = {
        .clk_src       = GPTIMER_CLK_SRC_DEFAULT,
        .direction     = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000,                 // 1 contagem = 1 us
    };
    ESP_ERROR_CHECK(gptimer_new_timer(&configuracao, &temporizador));

    const gptimer_event_callbacks_t eventos = {
        .on_alarm = ao_estourar_temporizador,
    };
    ESP_ERROR_CHECK(gptimer_register_event_callbacks(temporizador, &eventos, NULL));

    const gptimer_alarm_config_t alarme = {
        .alarm_count                = BASE_TEMPO_PERIODO_US,  // 200 us
        .reload_count               = 0,
        .flags.auto_reload_on_alarm = true,                   // repete sozinho
    };
    ESP_ERROR_CHECK(gptimer_set_alarm_action(temporizador, &alarme));

    ESP_ERROR_CHECK(gptimer_enable(temporizador));
    ESP_ERROR_CHECK(gptimer_start(temporizador));
}

// -----------------------------------------------------------------------------
// Bloqueia a tarefa até o próximo período. Retorna quantos períodos passaram
// desde a última chamada (normalmente 1). A tarefa de controle usa esse número
// para que o relógio da luz não perca tempo se ela atrasar.
// -----------------------------------------------------------------------------
uint32_t base_tempo_aguardar(void)
{
    return ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
}
