/*
 * =============================================================================
 *  CONTROLADOR DE CULTIVO DE PRECISÃO — ESP32 + FreeRTOS
 *  Projeto final de Microcontroladores
 * =============================================================================
 *
 *  Funções:
 *    - Rega automática pela umidade do solo (sensor capacitivo + bomba por PWM)
 *    - Exaustão pela temperatura do ar (DS1821 + relé R1, com histerese)
 *    - Fotoperíodo da iluminação (relé R2, ciclo de 24 h: vega 18/6, flora 12/12)
 *    - IHM: LCD 16x2 + 3 botões (8 combinações), configuração gravada na flash
 *    - Telemetria CSV pela USB para gerar gráficos
 *
 *  Este arquivo apenas cria as filas, inicializa o LCD e lança as tarefas.
 *  Cada tarefa está no seu próprio arquivo:
 *
 *    tarefa_sensores.c   tarefa_solo, tarefa_temperatura
 *    tarefa_ihm.c        tarefa_botoes, tarefa_ihm (menu e telas)
 *    tarefa_controle.c   tarefa_controle (rega, exaustor, luz)
 *    tarefa_telemetria.c tarefa_telemetria (CSV na serial)
 *    base_tempo.c        GPTimer que acorda todas as tarefas (sem delay/millis)
 *    lcd_hd44780.c       driver do LCD comandado pela interrupção
 *    sensor_temperatura.c driver do DS1821 (1-Wire por RMT)
 *    configuracao.c      valores padrão e gravação na flash (NVS)
 * =============================================================================
 */
#include <stdio.h>

#include "projeto.h"

// -----------------------------------------------------------------------------
// Filas do sistema. As de 1 posição funcionam como "caixa de correio": quem
// produz sobrescreve (xQueueOverwrite) e quem consome apenas consulta
// (xQueuePeek). Assim vários leitores enxergam sempre o valor mais recente.
// -----------------------------------------------------------------------------
QueueHandle_t fila_solo;
QueueHandle_t fila_temperatura;
QueueHandle_t fila_configuracao;
QueueHandle_t fila_estado;
QueueHandle_t fila_botoes;
QueueHandle_t fila_comandos;

// Tamanho da pilha (bytes), prioridade (maior = mais urgente) e núcleo de cada tarefa
#define PILHA_PEQUENA 3072
#define PILHA_GRANDE  4096

static void criar_tarefa(TaskFunction_t funcao, const char *nome, uint32_t pilha,
                         UBaseType_t prioridade, BaseType_t nucleo, uint32_t periodo_ms)
{
    TaskHandle_t tarefa = NULL;
    BaseType_t criada = xTaskCreatePinnedToCore(funcao, nome, pilha, NULL, prioridade, &tarefa, nucleo);
    configASSERT(criada == pdPASS);
    base_tempo_agendar(tarefa, periodo_ms);
}

void app_main(void)
{
    printf("\n");
    printf("==============================================================\n");
    printf("  CONTROLADOR DE CULTIVO DE PRECISAO - ESP32 + FreeRTOS\n");
    printf("  Solo GPIO34 | DS1821 GPIO27 | Bomba GPIO25 | R1 GPIO26 | R2 GPIO23\n");
    printf("  Telemetria: linhas iniciadas por DADOS, (CSV, 1 por segundo)\n");
    printf("==============================================================\n");

    // 1) Memória não volátil e filas
    configuracao_iniciar_memoria();

    fila_solo         = xQueueCreate(1, sizeof(leitura_solo_t));
    fila_temperatura  = xQueueCreate(1, sizeof(leitura_temperatura_t));
    fila_configuracao = xQueueCreate(1, sizeof(configuracao_t));
    fila_estado       = xQueueCreate(1, sizeof(estado_atuadores_t));
    fila_botoes       = xQueueCreate(8, sizeof(evento_botao_t));
    fila_comandos     = xQueueCreate(4, sizeof(comando_t));
    configASSERT(fila_solo && fila_temperatura && fila_configuracao &&
                 fila_estado && fila_botoes && fila_comandos);

    // 2) Valores iniciais: todas as caixas de correio começam preenchidas para
    //    que nenhuma tarefa leia lixo antes da primeira medição.
    configuracao_t cfg;
    configuracao_carregar(&cfg);
    xQueueOverwrite(fila_configuracao, &cfg);

    const leitura_solo_t        solo_inicial  = { .adc_media = 0, .umidade_pct = 0, .valida = false };
    const leitura_temperatura_t temp_inicial  = { .celsius = 0, .valida = false, .modelo = SENSOR_AUSENTE };
    const estado_atuadores_t    estado_inicial = { 0 };
    xQueueOverwrite(fila_solo, &solo_inicial);
    xQueueOverwrite(fila_temperatura, &temp_inicial);
    xQueueOverwrite(fila_estado, &estado_inicial);

    // 3) LCD: cria a fila do driver antes de a interrupção começar a consumi-la
    lcd_iniciar();

    // 4) Tarefas. O núcleo 1 fica com aquisição e controle; o núcleo 0 com a
    //    interface e a serial.
    //            função              nome          pilha          prior. núcleo período
    criar_tarefa(tarefa_botoes,      "botoes",      PILHA_PEQUENA, 5,     0,     PERIODO_BOTOES_MS);
    criar_tarefa(tarefa_solo,        "solo",        PILHA_PEQUENA, 4,     1,     PERIODO_SOLO_MS);
    criar_tarefa(tarefa_controle,    "controle",    PILHA_GRANDE,  4,     1,     PERIODO_CONTROLE_MS);
    criar_tarefa(tarefa_temperatura, "temperatura", PILHA_GRANDE,  3,     1,     PERIODO_TEMPERATURA_MS);
    criar_tarefa(tarefa_ihm,         "ihm",         PILHA_GRANDE,  3,     0,     PERIODO_IHM_MS);
    criar_tarefa(tarefa_telemetria,  "telemetria",  PILHA_GRANDE,  2,     0,     PERIODO_TELEMETRIA_MS);

    // 5) Liga a base de tempo: a partir daqui as tarefas passam a ser acordadas.
    base_tempo_iniciar();

    // app_main termina aqui; o FreeRTOS continua executando as tarefas.
}
