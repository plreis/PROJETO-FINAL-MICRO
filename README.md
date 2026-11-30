# PROJETO-FINAL-MICRO

Controlador de cultivo de precisão com ESP32: projeto final da disciplina de Microcontroladores (UTFPR).

O ESP32 cuida sozinho da rega (sonda de solo → bomba PWM), da exaustão (DS1821 → relé R1) e da iluminação por fotoperíodo (relé R2). A IHM usa um LCD 16×2 e 3 botões.

## Estrutura

| Pasta | Conteúdo |
|---|---|
| [`Precision_Farm/`](Precision_Farm/) | Firmware ESP-IDF (`main/`), referências e versão anterior |
| [`projeto_final_micro/`](projeto_final_micro/) | Guia de montagem, diagrama Wokwi, esquema elétrico, croqui e testes de bancada |
| [`docs/adr/`](docs/adr/) | Decisões de projeto |
| [`.scratch/controlador-cultivo/issues/`](.scratch/controlador-cultivo/issues/) | Tickets das fases do trabalho |
| [`GLOSSARY.md`](GLOSSARY.md) | Vocabulário do projeto |

Abra `controlador_cultivo.code-workspace` no VS Code para ter firmware e Wokwi lado a lado.

## Compilar

```bash
source ~/.espressif/tools/activate_idf_v6.1.sh
cd Precision_Farm
idf.py build flash monitor
```

O guia completo de montagem e simulação está em [`projeto_final_micro/README.md`](projeto_final_micro/README.md).
