/*
 * =============================================================================
 *  tarefa_telemetria.c — Uma linha CSV por segundo na serial (115200 baud)
 * =============================================================================
 *
 *  As linhas começam com "DADOS," para facilitar o filtro no computador e geram
 *  os gráficos do relatório (temperatura x exaustor, umidade x bomba, etc.).
 *  O microcontrolador não depende do computador: esta saída só observa.
 * =============================================================================
 */
#include <stdio.h>

#include "projeto.h"

static const char *texto_estado_rega(estado_rega_t estado)
{
    switch (estado) {
    case REGA_REGANDO:     return "regando";
    case REGA_INFILTRANDO: return "pausa";
    case REGA_BLOQUEADA:   return "bloqueada";
    default:               return "aguarda";
    }
}

void tarefa_telemetria(void *parametro)
{
    uint32_t segundos = 0;

    printf("DADOS,tempo_s,umidade_pct,adc_solo,temperatura_c,bomba_pct,exaustor,luz,rega,agua_ml\n");

    while (1) {
        segundos += base_tempo_aguardar();           // acorda a cada 1 s

        leitura_solo_t        solo;
        leitura_temperatura_t temperatura;
        estado_atuadores_t    estado;
        xQueuePeek(fila_solo, &solo, 0);
        xQueuePeek(fila_temperatura, &temperatura, 0);
        xQueuePeek(fila_estado, &estado, 0);

        char texto_temperatura[12] = "nan";          // "nan" = sensor ausente
        if (temperatura.valida) {
            snprintf(texto_temperatura, sizeof(texto_temperatura), "%.1f", temperatura.celsius);
        }

        printf("DADOS,%lu,%.1f,%d,%s,%u,%d,%d,%s,%.1f\n",
               (unsigned long)segundos,
               solo.valida ? solo.umidade_pct : -1.0f,
               solo.adc_media,
               texto_temperatura,
               estado.bomba_pct,
               estado.exaustor_ligado,
               estado.luz_ligada,
               texto_estado_rega(estado.estado_rega),
               estado.agua_ml);
    }
}
