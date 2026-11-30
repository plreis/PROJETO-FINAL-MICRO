# Controlador de cultivo

O projeto reúne irrigação, exaustão e iluminação de uma unidade de cultivo.

## Vocabulário

**Umidade relativa do substrato** é a leitura do sensor de solo expressa em uma escala entre as referências seca e molhada adotadas na calibração.

**Exaustão** é a retirada de ar do ambiente de cultivo pelo ventilador.

**Iluminação de cultivo** é a luz fornecida pelo LED à área de cultivo durante o período definido pelo usuário.

**Contato seco** é o par de terminais que abre ou fecha o circuito alimentado pela fonte da carga externa. Cada canal tem seu próprio comum (COM) e seu próprio contato normalmente aberto (NA).

**Painel de operação** é a face da caixa onde o usuário consulta o display e aciona os botões.

**Fotoperíodo** é a duração da fase iluminada em cada ciclo de luz e escuro do cultivo.

**Limiar de rega** é o valor de umidade do substrato configurado para iniciar a irrigação.

**Alvo de rega** é a umidade do substrato em que a irrigação é interrompida; fica sempre acima do **Limiar de rega**.

**Pulso de rega** é um acionamento da bomba de duração limitada, seguido de uma **Pausa de infiltração**.

**Pausa de infiltração** é o intervalo sem bomba em que a água se distribui no substrato antes de uma nova leitura.

**Rega bloqueada** é a condição em que vários **Pulsos de rega** seguidos não elevaram a umidade; a irrigação automática só volta após uma rega manual.

**Combinação de botões** é o conjunto de botões do **Painel de operação** pressionados no mesmo toque; três botões dão oito combinações.
_Avoid_: acorde
