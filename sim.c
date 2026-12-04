/*
 * sim.c - a simulação, o histórico (avançar/retroceder) e as regras de
 * edição de tarefas.
 *
 * Junta, nesta ordem, src/core/sim.c, src/core/history.c e
 * src/core/edicao.c da versão organizada em pastas. Cada trecho começa com
 * um divisor e com o comentário de cabeçalho original. Os #include de
 * todos os trechos ficam juntos logo abaixo.
 */
#include "sim.h"
#include "config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ===========================================================================
 * Seção sim.c (originalmente src/core/sim.c)
 * =========================================================================== */
/*
 * sim.c - ciclo de simulação (ver sim.h para o modelo de tempo).
 *
 * É AQUI que o "sistema operacional simulado" acontece. Tudo o que o resto do
 * programa faz (ler arquivo, desenhar Gantt, menus) existe para alimentar ou
 * mostrar o que este arquivo calcula.
 *
 * A ideia central: o tempo anda em "ticks" (batidas de relógio). A cada tick
 * executamos SEMPRE os mesmos 5 passos, nesta ordem:
 *   1. chegadas: tarefas cuja próxima ativação vence em t entram na fila;
 *   2. escalonamento: escolhe as M tarefas de maior prioridade (M = CPUs)
 *      entre as prontas e as que estavam executando; as demais ficam (ou
 *      voltam) para a fila de prontos (preempção);
 *   3. execução: cada CPU ocupada consome 1 tick da sua tarefa; CPU sem
 *      tarefa fica desligada neste tick;
 *   4. verificações no instante t+1: fim de ativação, término (10ª
 *      ativação) e perda de prazo;
 *   5. t++ e grava o snapshot.
 *
 * Vocabulário que aparece o tempo todo:
 *   - tarefa: um programa periódico (ex.: "rode 20 ticks a cada 100").
 *   - ativação (job): cada vez que a tarefa "acorda" para trabalhar. Uma
 *     tarefa periódica tem uma ativação por período; no Projeto A são 10.
 *   - TCB: a ficha da tarefa (sched.h, seção task.h). Tudo sobre ela está lá.
 *   - tick t: o intervalo de tempo [t, t+1).
 */

/* =========================================================================
 * 1. GERENCIAMENTO DE EVENTOS E SNAPSHOTS DA SIMULAÇÃO
 * ========================================================================= */

//Registra um evento ocorrido (chegada, fim de ativação, perda de prazo, sorteio ou fim de quantum) 
//no vetor dinâmico de eventos da simulação. Dobra a capacidade do vetor se ele ficar cheio.
const char *estado_nome(EstadoTarefa e) {
    switch (e) {
    case T_NOVA: return "nova (não chegou)";
    case T_PRONTA: return "pronta";
    case T_EXECUTANDO: return "executando";
    case T_SUSPENSA: return "suspensa";
    case T_TERMINADA: return "terminada";
    }
    return "?";
}

/* Igual a estado_nome, mas quando a tarefa está suspensa acrescenta o
 * motivo. É o que o comando `t id` mostra. */
const char *estado_descricao(const TCB *k) {
    if (k->estado != T_SUSPENSA) return estado_nome(k->estado);
    /* Servidor parado sem ser pelo usuário: ou acabou a capacidade (espera a
     * recarga), ou não há aperiódica para ele (ocioso). BS não tem
     * capacidade, então só fica ocioso. */
    if (tcb_eh_servidor(k) && k->motivo == SUSP_PERIODO)
        return k->srv != SRV_BS && k->capacidade == 0 ? "suspensa: sem capacidade (espera a recarga)"
                                                      : "suspensa: ocioso (nenhuma aperiódica para ele)";
    if (tcb_eh_aperiodica(k) && k->motivo == SUSP_PERIODO) return "suspensa: espera a próxima ocorrência";
    switch (k->motivo) {
    case SUSP_PERIODO: return "suspensa: próximo período";
    case SUSP_USUARIO: return "suspensa: pelo usuário";
    default: return "suspensa";
    }
}

/* Só a suspensão feita pelo usuário "trava" a tarefa de verdade. A espera
 * pelo próximo período acaba sozinha, então não conta como travada. Muita
 * lógica abaixo depende desta distinção. */
bool suspensa_pelo_usuario(const TCB *k) {
    return k->estado == T_SUSPENSA && k->motivo == SUSP_USUARIO;
}

bool tcb_eh_servidor(const TCB *k) { return k->tipo == TIPO_SERVIDOR; }

bool tcb_eh_aperiodica(const TCB *k) { return k->tipo == TIPO_APERIODICA || k->tipo == TIPO_ESPORADICA; }

/* Chegada da ativação j. A periódica anota a hora em chegadas[] (a chegada
 * pode ter sido empurrada por uma edição); a aperiódica e a esporádica têm a
 * hora fixa no arquivo, então ela é calculada e não precisa de vetor: assim
 * uma esporádica pode ter quantas ocorrências quiser (o vetor chegadas[] tem
 * só MAX_ATIVACOES posições). */
int tcb_chegada(const TCB *k, int j) {
    switch (k->tipo) {
    case TIPO_APERIODICA: return k->ingresso;
    case TIPO_ESPORADICA: return k->ingresso + k->ocorrencias[j];
    default: return k->chegadas[j];
    }
}

/* A ativação em andamento já perdeu o prazo? Periódica: o bit dela em
 * `perdas`. Aperiódica/esporádica: as perdas são marcadas em ordem (ver o
 * passo 4), então ela perdeu se o contador já passou dela. */
bool tcb_prazo_perdido(const TCB *k) {
    if (tcb_eh_aperiodica(k)) return k->prazos_conferidos > k->concluidas;
    return k->concluidas < MAX_ATIVACOES && (k->perdas & (1u << k->concluidas));
}

/* Coluna "ativ." das tabelas (7 caracteres): concluídas/total, com o total
 * de cada tipo (periódica 10, aperiódica 1, esporádica = nº de ocorrências);
 * o servidor não tem ativações, então mostra a capacidade que resta/cheia
 * ("cap 1/2"), e o BS, que não tem capacidade, só "BS". */
void tcb_texto_ativacoes(const TCB *k, char *buf, size_t tam) {
    if (k->srv == SRV_BS) snprintf(buf, tam, "%7s", "BS");
    else if (tcb_eh_servidor(k)) snprintf(buf, tam, "cap %d/%d", k->capacidade, k->duracao);
    else snprintf(buf, tam, "%4d/%-2d", k->concluidas, k->total_ativacoes);
}

/* Nome de cada tipo de evento, para as listas de eventos do passo a passo. */
const char *evento_nome(TipoEvento t) {
    switch (t) {
    case EV_CHEGADA: return "chegada";
    case EV_FIM_ATIVACAO: return "fim de ativação";
    case EV_TERMINO: return "término";
    case EV_PRAZO_PERDIDO: return "perda de prazo";
    case EV_SORTEIO: return "sorteio";
    case EV_PREEMPCAO: return "preempção";
    case EV_FIM_QUANTUM: return "fim de quantum";
    case EV_RECARGA: return "recarga da capacidade";
    case EV_ATENDIMENTO: return "entrou no servidor";
    case EV_DESCARTE: return "capacidade descartada";
    default: return "?";
    }
}

/* Nome do evento para as listas de texto (painel do tick no terminal e na
 * janela, lista do modo completo). Na linha de um servidor, EV_CHEGADA só
 * acontece uma vez: é a ENTRADA dele no sistema (os períodos seguintes são
 * recargas, ver chegada_servidor). Ela leva o mesmo nome do losango do Gantt
 * porque o professor pediu, no atendimento do Projeto B, uma sinalização na
 * entrada de cada servidor: assim ela aparece igual no gráfico e no texto,
 * e não se confunde com a chegada de uma tarefa comum. */
const char *evento_nome_tarefa(const TCB *k, TipoEvento t) {
    if (t == EV_CHEGADA && tcb_eh_servidor(k)) return "entrada do servidor";
    return evento_nome(t);
}

/* Monta o TCB inicial de uma tarefa a partir do que veio da configuração.
 * O memset zera TUDO primeiro (contadores, bits de perda, estatísticas), e
 * depois só preenchemos o que não é zero. */
void tcb_iniciar(TCB *k, const TarefaCfg *t) {
    memset(k, 0, sizeof *k); //zerar toda a memória da estrutura ou objeto apontado pelo ponteiro k
    /* O id é um vetor fixo dentro do TCB (ver ID_MAX em sched.h); snprintf
     * corta no tamanho do vetor e sempre coloca o '\0'. */
    snprintf(k->id, sizeof k->id, "%s", t->id);
    k->cor = t->cor;
    k->ingresso = t->ingresso;
    k->duracao = t->duracao;
    k->periodo = t->periodo;
    k->prazo = t->prazo;
    k->eventos_raw = t->eventos;
    k->eventos = (const char *const *)t->lista_ev;
    k->neventos = t->nev;
    k->estado = T_NOVA;            /* ainda não chegou ao sistema             */
    k->proxima_chegada = t->ingresso; /* a 1ª ativação chega no ingresso      */
    k->cpu = -1;                   /* -1 = não está em nenhuma CPU            */
    k->termino = -1;               /* -1 = ainda não terminou                 */
    /* Projeto B. A esporádica chega na 1ª ocorrência (ingresso + o 1º
     * instante da lista); aperiódica tem 1 ativação; periódica, 10. */
    k->tipo = t->tipo;
    k->srv = t->srv;
    k->ocorrencias = t->ocorrencias;
    k->total_ativacoes = t->tipo == TIPO_APERIODICA ? 1 : t->tipo == TIPO_ESPORADICA ? t->nocorr : MAX_ATIVACOES;
    if (t->tipo == TIPO_ESPORADICA && t->nocorr > 0) k->proxima_chegada = t->ingresso + t->ocorrencias[0];
    k->servidor = -1;              /* -1 = nenhum servidor está com ela       */
    k->ss_inicio = -1;             /* -1 = SS fora de intervalo ativo         */
}

/* A simulação acaba quando TODAS as tarefas estão terminadas. Servidores não
 * contam: eles existem para atender as outras, então terminam junto com a
 * última delas (passo 4 do tick). Sem esta exceção um servidor (que é
 * periódico e não tem "10 ativações") deixaria a simulação sem fim. */
static bool todas_terminadas(const Estado *e) {
    for (int i = 0; i < e->n; i++)
        if (!tcb_eh_servidor(&e->tarefas[i]) && e->tarefas[i].estado != T_TERMINADA) return false;
    return true;
}

/* =========================================================================
 * 2. INICIALIZAÇÃO E VERIFICAÇÃO DO ESTADO DA SIMULAÇÃO
 * ========================================================================= */

//Inicializa a estrutura do simulador no tick 0, carrega o algoritmo de escalonamento, 
//aloca a matriz do Gráfico de Gantt e salva o primeiro snapshot de memória.
void sim_iniciar(Simulador *s, const Config *cfg, bool historico, uint64_t semente) {
    memset(s, 0, sizeof *s);
    s->historico = historico;
    Estado *e = &s->atual;
    e->ncpus = cfg->ncpus;
    e->quantum = cfg->quantum;
    e->alg = cfg->algoritmo;
    e->rng = semente ? semente : 0x5EED5EEDull;
    e->n = cfg->n;
    /* `cfg->n ? cfg->n : 1`: calloc/malloc de tamanho 0 pode devolver NULL;
     * pedir ao menos 1 evita tratar esse caso em todo lugar. */
    e->tarefas = xcalloc((size_t)(cfg->n ? cfg->n : 1), sizeof(TCB));
    for (int i = 0; i < cfg->n; i++) tcb_iniciar(&e->tarefas[i], &cfg->tarefas[i]);
    e->fim = todas_terminadas(e);
    s->largura = cfg->n;   /* colunas do rastro do Gantt = número de tarefas */
    hist_gravar(s);        /* o instante 0 também é um snapshot              */
}

/* Libera tudo que o simulador alocou. O memset final deixa a estrutura
 * zerada para que uma segunda chamada de sim_liberar não libere duas vezes. */
void sim_liberar(Simulador *s) {
    estado_liberar(&s->atual);
    for (int k = 0; k < s->nsnaps; k++) estado_liberar(&s->snaps[k]);
    free(s->snaps);
    free(s->cel);
    free(s->cpu);
    free(s->srv);
    free(s->ncpus_col);
    free(s->ev);
    memset(s, 0, sizeof *s);
}

/* Começa a próxima ativação pendente (a de número `concluidas`, contando de
 * 0). Se a tarefa já terminou 3 ativações, a próxima é a de índice 3, e a
 * hora em que ela chegou está guardada em chegadas[3].
 *
 * O prazo (deadline absoluto) é a chegada DESTA ativação + o prazo relativo
 * do arquivo. Ex.: chegou em 30, prazo 10 -> precisa terminar até o instante 40.
 *
 * `agora` é o instante em que a ativação passa a disputar a CPU: o da chegada
 * (passo 1 do tick) ou, se ela estava acumulada atrás da anterior, o fim do
 * tick em que a anterior terminou. É quando a ativação entra no fim da fila
 * de prontas, por isso vira o fila_desde (ver sched.h). */
static void iniciar_ativacao(TCB *k, int agora) {
    k->restante = k->duracao;
    k->chegada_atual = tcb_chegada(k, k->concluidas);
    /* Aperiódica sem prazo (prazo 0): não há deadline; -1 só aparece na tela. */
    k->deadline_abs = k->prazo > 0 ? k->chegada_atual + k->prazo : -1;
    k->quantum_usado = 0;
    k->fila_desde = agora;
}

/* ------------------------------------------------------------ servidores */
/*
 * Projeto B: tarefas aperiódicas e esporádicas executadas por servidores
 * (seção 2.8 do capítulo "Escalonamento de Tempo Real").
 *
 * Como encaixa no tick:
 *   - sem nenhum servidor no sistema, a aperiódica/esporádica disputa a CPU
 *     direto com as periódicas (ver sim_ha_servidor e prioridade_candidata);
 *   - havendo servidor, quando ela chega entra na FILA DE APERIÓDICAS, que é
 *     global: as que têm prazo pelo deadline (EDF), as sem prazo em FIFO,
 *     como no capítulo (ver cmp_fila);
 *   - o servidor é uma tarefa periódica: a prioridade dele é a que o
 *     algoritmo der (RM: o período; EDF: chegada_atual + prazo), com a mesma
 *     cadeia de desempate (req. 4.3);
 *   - a CAPACIDADE é global por servidor e pode ser gasta em várias CPUs ao
 *     mesmo tempo (respostas do professor: "o SS é global, logo, uma
 *     capacidade global que pode ser consumida em uma ou mais CPUs" e "o
 *     mesmo vale para qualquer servidor"). Cada CPU executa uma tarefa só:
 *     um servidor com capacidade c executa até c aperiódicas no mesmo tick,
 *     cada uma numa CPU, e cada CPU-tick gasta 1 da capacidade. Como o
 *     relógio é discreto (1 tick = 1 unidade de tempo), é assim que a
 *     execução nunca passa da capacidade: com 1 sobrando, só a primeira da
 *     fila do servidor executa (escolha da equipe, aceita pelo professor);
 *   - por isso quem disputa a CPU não é o servidor, e sim cada aperiódica que
 *     ele vai executar neste tick (um "trabalhador"), com a prioridade DO
 *     SERVIDOR. Os trabalhadores são as aperiódicas que já estão com ele e,
 *     se sobrar capacidade, as próximas da fila (preparar_servidores);
 *   - a aperiódica que ganha uma CPU por um servidor fica com ele: passa a
 *     ser inacessível para os outros servidores (req. 2.2 da parte B), mesmo
 *     quando perde a CPU e mesmo quando a capacidade dele acaba (aí ela
 *     espera a recarga dele: resposta do professor). Ela só é solta quando
 *     termina a ativação, ou se ela ou o servidor for suspenso/encerrado pelo
 *     usuário;
 *   - executar 1 tick gasta 1 do `restante` da aperiódica e 1 da capacidade
 *     do servidor. No Gantt a linha do servidor mostra que ele executou (em
 *     pelo menos uma CPU) e a da aperiódica mostra a execução dela, cada uma
 *     com o seu desenho (req. 4 da parte B); a linha de cada CPU mostra a
 *     aperiódica e o servidor dela;
 *   - o BS fica de fora da disputa: depois que todos escolheram, ele usa as
 *     CPUs que sobraram, uma aperiódica em cada. Por isso nunca atrasa
 *     ninguém.
 *
 * O que muda de um servidor para outro é só COMO a capacidade volta:
 *   PS e DS: volta cheia no início de cada período (no passo 1);
 *     PS: sem aperiódica pendente, ele perde o que sobrou (o capítulo: "a
 *         tarefa PS se suspende até a sua nova chegada");
 *     DS: guarda a capacidade até o fim do período;
 *   SS: volta só o que foi consumido, no instante RT = início do intervalo
 *       ativo + período.
 */

/* Aperiódica "livre" = está na fila: tem ativação pendente, nenhum servidor
 * está com ela e o usuário não a suspendeu. (Uma que está com um servidor
 * fica PRONTA enquanto ele não executa, mas não está livre.) */
static bool aperiodica_livre(const TCB *k) {
    return tcb_eh_aperiodica(k) && k->restante > 0 && k->servidor < 0 && k->estado == T_PRONTA;
}

/* Ordem da fila de aperiódicas (resposta do professor sobre a seção 2.8.2
 * do capítulo): "se a tarefa aperiódica não tem deadline (valor zero), então
 * é FIFO; se ela tem deadline, o escalonamento dentro do servidor deve
 * considerar essa informação (p.ex. usar EDF)". Então:
 *   1. quem tem prazo vem antes de quem não tem (aperiódica com prazo 0);
 *   2. entre as que têm prazo, o deadline absoluto mais próximo (EDF);
 *   3. depois, FIFO pela chegada da ativação; se chegaram juntas, a de
 *      menor id (id_comparar), para ser sempre a mesma.
 * Ex.: chegam juntas A1 (prazo 20), A2 (prazo 3) e A0 (sem prazo): a fila é
 * A2, A1, A0. Só sem prazo nenhum a fila é FIFO pura, como no capítulo. */
static int cmp_fila(const TCB *a, const TCB *b) {
    bool pa = a->prazo > 0, pb = b->prazo > 0;
    if (pa != pb) return pa ? -1 : 1;
    if (pa && a->deadline_abs != b->deadline_abs) return a->deadline_abs < b->deadline_abs ? -1 : 1;
    if (a->chegada_atual != b->chegada_atual) return a->chegada_atual < b->chegada_atual ? -1 : 1;
    return id_comparar(a->id, b->id);
}

/* Ordena os índices `v` (aperiódicas) pela ordem da fila (cmp_fila).
 * Ordenação por inserção: são poucas tarefas, e assim não há uma fila
 * guardada para copiar em cada snapshot (a ordem sai do TCB). */
static void ordenar_pela_fila(const Estado *e, int *v, int n) {
    for (int j = 1; j < n; j++) {
        int x = v[j], p = j;
        while (p > 0 && cmp_fila(&e->tarefas[x], &e->tarefas[v[p - 1]]) < 0) {
            v[p] = v[p - 1];
            p--;
        }
        v[p] = x;
    }
}

/* As aperiódicas que estão com o servidor `sv` (se `sv` < 0: as livres, que
 * estão na fila), na ordem da fila. Devolve quantas; `v` precisa de e->n
 * posições. */
static int aperiodicas_de(const Estado *e, int sv, int *v) {
    int m = 0;
    for (int i = 0; i < e->n; i++) {
        const TCB *a = &e->tarefas[i];
        if (sv < 0 ? aperiodica_livre(a) : tcb_eh_aperiodica(a) && a->servidor == sv) v[m++] = i;
    }
    ordenar_pela_fila(e, v, m);
    return m;
}

/* Existe algum servidor no sistema (que ainda não terminou)? Sem nenhum, a
 * aperiódica e a esporádica disputam a CPU direto com as periódicas, na
 * prioridade delas (resposta do professor: "se não tiver nenhum servidor, as
 * tarefas aperiódicas concorrem com as periódicas diretamente"). Um servidor
 * suspenso pelo usuário, ou que ainda não chegou, continua contando: ele
 * existe, e a aperiódica espera por ele. */
bool sim_ha_servidor(const Estado *e) {
    for (int i = 0; i < e->n; i++)
        if (tcb_eh_servidor(&e->tarefas[i]) && e->tarefas[i].estado != T_TERMINADA) return true;
    return false;
}

/* Prioridade de uma candidata. A periódica vai direto ao escalonador (o
 * servidor também, em preparar_servidores; a aperiódica que disputa por ele
 * copia a prioridade dele, em escalonar). Sem nenhum servidor no sistema (ver
 * sim_ha_servidor), a aperiódica/esporádica disputa com a prioridade dela, e
 * o escalonador só sabe calcular a prioridade de uma tarefa periódica: ele
 * recebe uma CÓPIA dela vista como periódica, e só a
 * prioridade calculada volta para o TCB (o período e o prazo não mudam):
 *   - esporádica: período = intervalo mínimo |periodo|, o pior caso de
 *     chegada dela (é como o capítulo a trata no RM);
 *   - aperiódica com prazo: período = prazo, a única medida de urgência que
 *     ela tem (no RM isso vira o Deadline Monotonic do capítulo);
 *   - aperiódica sem prazo: período e deadline "infinitos" (PRIO_SEM_PRAZO),
 *     a menor prioridade no RM e no EDF: ela usa o tempo que sobrar, e entre
 *     elas vale o desempate comum (critério 3: quem ingressou antes).
 * Ex.: RM com T1 (período 10) e A (aperiódica, prazo 4): A tem prioridade 4
 * e passa na frente de T1; sem prazo, A só executa quando T1 não quer a CPU. */
#define PRIO_SEM_PRAZO 1000000000
static const char *prioridade_candidata(const Escalonador *esc, TCB *k, int t, char *erro, size_t tam) {
    if (!tcb_eh_aperiodica(k)) return sched_atualizar(esc, k, t, erro, tam);
    TCB v = *k;
    if (k->tipo == TIPO_ESPORADICA) v.periodo = -k->periodo;
    else v.periodo = k->prazo > 0 ? k->prazo : PRIO_SEM_PRAZO;
    if (v.prazo <= 0) v.prazo = PRIO_SEM_PRAZO;
    if (v.deadline_abs < 0) v.deadline_abs = PRIO_SEM_PRAZO;
    const char *m = sched_atualizar(esc, &v, t, erro, tam);
    if (!m) {
        k->prio_nominal = v.prio_nominal;
        k->prio_ativa = v.prio_ativa;
    }
    return m;
}

/* Servidor que pode trabalhar: já entrou no sistema, não terminou e não foi
 * suspenso pelo usuário. */
static bool servidor_ativo(const TCB *k) {
    return tcb_eh_servidor(k) && k->liberadas > 0 && k->estado != T_TERMINADA && !suspensa_pelo_usuario(k);
}

/* O servidor `sv` tira a aperiódica `a` da fila e fica com ela (req. 2.2 da
 * parte B). Acontece quando ela ganha uma CPU por ele, então o evento marca
 * no Gantt o instante e a CPU em que ela entrou no servidor. */
static void servidor_pegar(Simulador *s, int sv, int a) {
    Estado *e = &s->atual;
    e->tarefas[a].servidor = sv;
    evento_add(s, e->t, e->t, EV_ATENDIMENTO, a, e->tarefas[a].concluidas, e->tarefas[a].cpu);
    s->ev[s->nev - 1].aux = sv;
}

/* O servidor `sv` parou (terminou): solta todas as aperiódicas dele. */
static void servidor_soltar_todas(Estado *e, int sv) {
    for (int i = 0; i < e->n; i++)
        if (tcb_eh_aperiodica(&e->tarefas[i]) && e->tarefas[i].servidor == sv) e->tarefas[i].servidor = -1;
}

/* SS: aplica as recargas que já venceram (instante <= t). Cada uma devolve a
 * capacidade consumida num intervalo ativo; o teto é a capacidade cheia. */
static void ss_aplicar_recargas(Simulador *s, int i) {
    TCB *k = &s->atual.tarefas[i];
    int t = s->atual.t;
    for (int r = 0; r < k->nrecargas;) {
        if (k->recarga_inst[r] > t) {
            r++;
            continue;
        }
        int q = k->recarga_qtd[r];
        k->capacidade += q;
        if (k->capacidade > k->duracao) k->capacidade = k->duracao;
        k->restante = k->capacidade;
        evento_add(s, t, t, EV_RECARGA, i, k->liberadas - 1, -1);
        s->ev[s->nev - 1].aux = q;
        /* tira a recarga r do vetor, puxando as seguintes uma posição */
        for (int j = r + 1; j < k->nrecargas; j++) {
            k->recarga_inst[j - 1] = k->recarga_inst[j];
            k->recarga_qtd[j - 1] = k->recarga_qtd[j];
        }
        k->nrecargas--;
    }
}

/* SS: fim do intervalo ativo (o servidor deixou de estar pronto: acabou a
 * capacidade ou não há mais aperiódica para ele). O capítulo: a recarga
 * acontece em RT = início do intervalo ativo + período e devolve o que foi
 * consumido NESTE intervalo. Ex. da figura 2.17: o intervalo começa em 4,5,
 * C consome 1 e a recarga de 1 fica para 4,5 + 10 = 14,5.
 * Se o intervalo durou um período inteiro (o SS ficou pronto, mas preso atrás
 * de tarefas mais prioritárias), RT já passou: a recarga é aplicada agora,
 * que é o primeiro instante em que se sabe quanto recarregar. */
static void ss_fechar_intervalo(Simulador *s, int i) {
    TCB *k = &s->atual.tarefas[i];
    if (k->ss_consumido > 0) {
        int rt = k->ss_inicio + k->periodo;
        if (k->nrecargas < MAX_RECARGAS) {
            k->recarga_inst[k->nrecargas] = rt;
            k->recarga_qtd[k->nrecargas] = k->ss_consumido;
            k->nrecargas++;
        } else {
            k->recarga_qtd[MAX_RECARGAS - 1] += k->ss_consumido;   /* lotou: ver MAX_RECARGAS */
        }
        if (rt <= s->atual.t) ss_aplicar_recargas(s, i);
    }
    k->ss_inicio = -1;
    k->ss_consumido = 0;
}

/* Passo 1 para um servidor: entrada no sistema e recargas. */
static void chegada_servidor(Simulador *s, int i) {
    Estado *e = &s->atual;
    TCB *k = &e->tarefas[i];
    int t = e->t;
    if (k->estado == T_TERMINADA) return;
    if (k->liberadas == 0) {
        /* Entrada do servidor (no ingresso): capacidade cheia. Fica
         * "suspenso: ocioso" até ter aperiódica para executar. O evento de
         * chegada na linha do servidor é desenhado como a entrada dele. */
        if (t < k->proxima_chegada) return;
        k->liberadas = 1;
        k->chegadas[0] = t;
        k->chegada_atual = t;
        k->deadline_abs = t + k->prazo;
        k->capacidade = k->srv == SRV_BS ? 0 : k->duracao;
        k->restante = k->capacidade;
        k->proxima_chegada = t + k->periodo;
        if (!suspensa_pelo_usuario(k)) {
            k->estado = T_SUSPENSA;
            k->motivo = SUSP_PERIODO;
        }
        evento_add(s, t, t, EV_CHEGADA, i, 0, -1);
        return;
    }
    if (k->srv == SRV_SS) {
        ss_aplicar_recargas(s, i);
    } else if ((k->srv == SRV_PS || k->srv == SRV_DS) && k->periodo > 0 && t >= k->proxima_chegada) {
        /* Novo período: capacidade cheia de novo, e o deadline (usado pelo
         * EDF) passa a ser o fim deste período (chegada + prazo). */
        int antes = k->capacidade;
        k->capacidade = k->duracao;
        k->restante = k->capacidade;
        k->chegada_atual = t;
        k->deadline_abs = t + k->prazo;
        k->liberadas++;
        k->proxima_chegada += k->periodo;
        if (k->proxima_chegada <= t) k->proxima_chegada = t + k->periodo;   /* edição pulou períodos */
        /* Só vira evento se a capacidade voltou de fato: um DS que não usou
         * nada no período já está cheio, e "recarga de 0" seria ruído. */
        if (k->duracao > antes) {
            evento_add(s, t, t, EV_RECARGA, i, k->liberadas - 1, -1);
            s->ev[s->nev - 1].aux = k->duracao - antes;
        }
    }
}

/* Marca se o servidor disputa a CPU neste tick. Quem disputa fica PRONTO
 * (ou continua EXECUTANDO, para valer o critério 1 do desempate); quem não
 * disputa fica "suspenso" (ocioso ou sem capacidade) e larga a CPU. O
 * `restante` do servidor espelha a capacidade: é o que ele ainda pode
 * executar, e é o que um escalonador por fórmula (ex.: LLF) enxerga. */
static void servidor_marcar(TCB *k, bool disputa, int t) {
    k->restante = k->capacidade;
    if (disputa) {
        if (k->estado != T_EXECUTANDO) k->estado = T_PRONTA;
        k->motivo = SUSP_NENHUM;
        if (k->srv == SRV_SS && k->ss_inicio < 0) {
            /* Começa um intervalo ativo. No EDF o prazo do SS conta daqui
             * (deadline = RT quando prazo = período), como no SS dinâmico. */
            k->ss_inicio = t;
            k->chegada_atual = t;
            k->deadline_abs = t + k->prazo;
        }
    } else {
        k->estado = T_SUSPENSA;
        k->motivo = SUSP_PERIODO;
        k->cpu = -1;
        k->quantum_usado = 0;
    }
}

/* O que uma aperiódica faz no tick atual, decidido por preparar_servidores
 * antes do escalonador (uma posição por tarefa; nas outras fica tudo -1). */
typedef struct {
    int srv;     /* servidor pelo qual ela disputa a CPU (-1 = não disputa por servidor) */
    int herda;   /* CPU em que o servidor executava e que ela continua (-1 = nenhuma) */
} Trabalho;

/* Passo 2a (antes do escalonador): decide o que cada servidor PS/DS/SS vai
 * tentar executar neste tick. Regras, nesta ordem:
 *   1. aperiódica cujo servidor parou (suspenso/encerrado pelo usuário), ou
 *      que foi ela mesma suspensa/encerrada, é solta: volta a valer a fila;
 *   2. SS que deixou de estar pronto fecha o intervalo ativo (recarga);
 *   3. servidor sem capacidade não executa nada (as dele esperam a recarga);
 *      sem nada dele e com a fila vazia, também não, e o PS perde a
 *      capacidade;
 *   4. os que sobram, do mais para o menos prioritário, ganham até
 *      `capacidade` trabalhadores (tr[i].srv): primeiro as aperiódicas que
 *      já estão com ele (na ordem da fila), depois as próximas da fila. Ex.:
 *      SS com capacidade 5 e a fila A1, A2: os trabalhadores são A1 e A2, e
 *      com 2 CPUs livres as duas executam juntas; com capacidade 1, só A1.
 * Um trabalhador que ainda estava na fila só fica com o servidor se ganhar
 * uma CPU (distribuir_aperiodicas): perdendo, ele continua livre.
 * Se o servidor estava executando e a aperiódica que ocupava a CPU dele não
 * disputa mais (terminou, por exemplo), o primeiro trabalhador sem CPU
 * continua o trabalho dele (tr[i].herda): conta como "estava executando" no
 * critério 1 e prefere a mesma CPU. Com 1 CPU é o servidor que segue na CPU
 * com a próxima aperiódica, como uma tarefa só.
 * Devolve false se o escalonador não conseguiu calcular uma prioridade
 * (motivo em s->erro), como em escalonar(). */
static bool preparar_servidores(Simulador *s, Trabalho *tr) {
    Estado *e = &s->atual;
    const Escalonador *esc = sched_obter(e->alg);
    int n = e->n, t = e->t;
    for (int i = 0; i < n; i++) tr[i].srv = tr[i].herda = -1;

    /* Uma aperiódica que executava direto (não havia servidor) e um servidor
     * foi adicionado: a partir de agora ela só executa por ele, então larga
     * a CPU e entra na fila. */
    if (sim_ha_servidor(e))
        for (int i = 0; i < n; i++) {
            TCB *a = &e->tarefas[i];
            if (tcb_eh_aperiodica(a) && a->servidor < 0 && a->estado == T_EXECUTANDO) {
                a->estado = T_PRONTA;
                a->cpu = -1;
            }
        }

    /* Regra 1. A capacidade acabar NÃO solta a tarefa: ela continua com o
     * servidor até terminar, esperando a recarga dele (resposta do professor:
     * "se o servidor perde a CPU ou fica sem capacidade no meio do
     * atendimento, a aperiódica continua presa a ele até terminar?" -> "Sim";
     * e no exemplo do SS: "ambas não terminam e têm que esperar o tempo de
     * renovação da capacidade do SS"). */
    for (int i = 0; i < n; i++) {
        TCB *a = &e->tarefas[i];
        if (!tcb_eh_aperiodica(a) || a->servidor < 0) continue;
        if (servidor_ativo(&e->tarefas[a->servidor]) && a->restante > 0 && a->estado != T_TERMINADA &&
            !suspensa_pelo_usuario(a))
            continue;
        if (a->estado == T_EXECUTANDO) {
            a->estado = T_PRONTA;
            a->cpu = -1;
        }
        a->servidor = -1;
    }

    int *fila = xmalloc((size_t)(n ? n : 1) * sizeof(int));
    int *dele = xmalloc((size_t)(n ? n : 1) * sizeof(int));
    int *ord = xmalloc((size_t)(n ? n : 1) * sizeof(int));
    int nf = aperiodicas_de(e, -1, fila), no = 0;

    /* Regra 2 */
    for (int i = 0; i < n; i++) {
        TCB *k = &e->tarefas[i];
        if (k->srv != SRV_SS || k->ss_inicio < 0) continue;
        if (!(servidor_ativo(k) && k->capacidade > 0 && (aperiodicas_de(e, i, dele) > 0 || nf > 0)))
            ss_fechar_intervalo(s, i);
    }

    /* Regra 3 */
    for (int i = 0; i < n; i++) {
        TCB *k = &e->tarefas[i];
        if (!tcb_eh_servidor(k) || k->srv == SRV_BS || !servidor_ativo(k)) continue;
        int presas = aperiodicas_de(e, i, dele);
        if (k->capacidade > 0 && (presas > 0 || nf > 0)) {
            if (k->srv == SRV_SS && k->ss_inicio < 0) {
                /* prioridade de quem abriria o intervalo agora (EDF) */
                k->chegada_atual = t;
                k->deadline_abs = t + k->prazo;
            }
            k->restante = k->capacidade;
            /* esgotou o quantum no tick anterior: fim da fila (como as
             * candidatas em escalonar, para um Round Robin por fórmula) */
            if (k->cpu >= 0 && k->quantum_usado >= e->quantum) k->fila_desde = t;
            if (sched_atualizar(esc, k, t, s->erro, sizeof s->erro)) {
                free(fila);
                free(dele);
                free(ord);
                return false;
            }
            ord[no++] = i;
            continue;
        }
        if (k->srv == SRV_PS && k->capacidade > 0 && presas == 0) {
            /* Nada pendente: o PS se suspende até o próximo período e a
             * capacidade dele fica para as periódicas (figura 2.15: em
             * t = 10 não há aperiódica e o PS não atende D, que chega em 12). */
            evento_add(s, t, t, EV_DESCARTE, i, k->liberadas - 1, -1);
            s->ev[s->nev - 1].aux = k->capacidade;
            k->capacidade = 0;
        }
        servidor_marcar(k, false, t);
    }

    /* Regra 4: do mais para o menos prioritário (mesma comparação do
     * escalonador; empate total fica na ordem do vetor). */
    for (int j = 1; j < no; j++) {
        int x = ord[j], p = j;
        while (p > 0 && sched_comparar(&e->tarefas[x], &e->tarefas[ord[p - 1]]) < 0) {
            ord[p] = ord[p - 1];
            p--;
        }
        ord[p] = x;
    }
    int prox = 0;   /* próxima da fila ainda sem servidor */
    for (int j = 0; j < no; j++) {
        int sv = ord[j];
        TCB *k = &e->tarefas[sv];
        int vagas = k->capacidade, ntrab = 0;
        int presas = aperiodicas_de(e, sv, dele);   /* dele[0..ntrab-1] = os trabalhadores, em ordem */
        for (int q = 0; q < presas && vagas > 0; q++, vagas--) dele[ntrab++] = dele[q];
        for (; prox < nf && vagas > 0; prox++, vagas--) dele[ntrab++] = fila[prox];
        bool na_cpu_dele = false;
        int herdeira = -1;
        for (int q = 0; q < ntrab; q++) {
            const TCB *a = &e->tarefas[dele[q]];
            tr[dele[q]].srv = sv;
            if (a->cpu >= 0 && a->cpu == k->cpu) na_cpu_dele = true;
            if (a->cpu < 0 && herdeira < 0) herdeira = dele[q];
        }
        if (k->estado == T_EXECUTANDO && k->cpu >= 0 && !na_cpu_dele && herdeira >= 0) tr[herdeira].herda = k->cpu;
        servidor_marcar(k, ntrab > 0, t);
    }

    /* Aperiódica que está com um PS/DS/SS mas não vai disputar a CPU (ele
     * está sem capacidade, ou a capacidade não dá para todas): larga a CPU
     * e espera, ainda com ele. */
    for (int i = 0; i < n; i++) {
        TCB *a = &e->tarefas[i];
        if (!tcb_eh_aperiodica(a) || a->servidor < 0 || tr[i].srv >= 0) continue;
        if (e->tarefas[a->servidor].srv == SRV_BS) continue;   /* o BS decide depois do escalonador */
        if (a->estado == T_EXECUTANDO) a->estado = T_PRONTA;
        a->cpu = -1;
        a->quantum_usado = 0;
    }
    free(fila);
    free(dele);
    free(ord);
    return true;
}

/* Passo 2c (depois do escalonador):
 *   1. cada trabalhador que ganhou uma CPU e ainda estava na fila passa a
 *      ser do servidor dele (evento "entrou no servidor");
 *   2. cada BS usa as CPUs que sobraram (na ordem do arquivo): primeiro as
 *      aperiódicas que já estão com ele, depois as da fila, uma por CPU;
 *   3. cada servidor fica EXECUTANDO se alguma aperiódica dele executa (a
 *      CPU dele, para o Gantt, é a de menor número), PRONTO se tem o que
 *      executar mas ficou sem CPU, ou suspenso. */
static void distribuir_aperiodicas(Simulador *s, const Trabalho *tr) {
    Estado *e = &s->atual;
    int n = e->n;

    for (int i = 0; i < n; i++)
        if (tr[i].srv >= 0 && e->tarefas[i].servidor < 0 && e->tarefas[i].estado == T_EXECUTANDO)
            servidor_pegar(s, tr[i].srv, i);

    /* CPUs já ocupadas: tudo que o escalonador pôs para executar (as
     * aperiódicas do BS não passaram por ele e ainda têm a CPU do tick
     * anterior, então não contam). */
    bool ocupada[MAX_CPUS] = {false};
    for (int i = 0; i < n; i++) {
        const TCB *k = &e->tarefas[i];
        if (k->estado != T_EXECUTANDO || tcb_eh_servidor(k) || k->cpu < 0 || k->cpu >= MAX_CPUS) continue;
        if (tcb_eh_aperiodica(k) && k->servidor >= 0 && e->tarefas[k->servidor].srv == SRV_BS) continue;
        ocupada[k->cpu] = true;
    }
    int *v = xmalloc((size_t)(n ? n : 1) * sizeof(int));
    for (int i = 0; i < n; i++) {
        if (e->tarefas[i].srv != SRV_BS || !servidor_ativo(&e->tarefas[i])) continue;
        int m = aperiodicas_de(e, i, v);           /* as dele primeiro...  */
        m += aperiodicas_de(e, -1, v + m);         /* ...depois as da fila */
        for (int q = 0; q < m; q++) {
            TCB *a = &e->tarefas[v[q]];
            /* Volta para a mesma CPU se ela estiver livre; senão, a menor livre. */
            int c = a->cpu >= 0 && a->cpu < e->ncpus && !ocupada[a->cpu] ? a->cpu : -1;
            for (int x = 0; x < e->ncpus && c < 0; x++)
                if (!ocupada[x]) c = x;
            if (c >= 0) {
                ocupada[c] = true;
                a->cpu = c;
                a->estado = T_EXECUTANDO;
                a->motivo = SUSP_NENHUM;
                if (a->servidor < 0) servidor_pegar(s, i, v[q]);
            } else if (a->servidor == i) {
                if (a->estado == T_EXECUTANDO) {
                    /* estava executando e uma tarefa mais prioritária pegou a CPU */
                    a->preempcoes++;
                    evento_add(s, e->t, e->t, EV_PREEMPCAO, v[q], a->concluidas, a->cpu);
                    a->estado = T_PRONTA;
                }
                a->cpu = -1;
                a->quantum_usado = 0;
            }
        }
    }
    free(v);

    for (int i = 0; i < n; i++) {
        TCB *k = &e->tarefas[i];
        if (!tcb_eh_servidor(k) || !servidor_ativo(k)) continue;
        /* tem = tem o que executar neste tick: PS/DS/SS, algum trabalhador;
         * BS, alguma aperiódica com ele ou na fila */
        int cpu = -1;
        bool tem = false;
        for (int j = 0; j < n; j++) {
            const TCB *a = &e->tarefas[j];
            if (!tcb_eh_aperiodica(a)) continue;
            if (a->servidor == i && a->estado == T_EXECUTANDO && (cpu < 0 || a->cpu < cpu)) cpu = a->cpu;
            if (k->srv == SRV_BS ? a->servidor == i || aperiodica_livre(a) : tr[j].srv == i) tem = true;
        }
        if (cpu >= 0) {
            if (k->estado != T_EXECUTANDO || k->cpu < 0 || k->quantum_usado >= e->quantum) k->quantum_usado = 0;
            k->estado = T_EXECUTANDO;
            k->motivo = SUSP_NENHUM;
            k->cpu = cpu;
            continue;
        }
        /* Nenhuma aperiódica dele executa. Se estava executando e ainda tem o
         * que executar, perdeu a CPU para uma tarefa mais prioritária:
         * preempção (a aperiódica que estava na CPU anota a dela). */
        if (k->estado == T_EXECUTANDO && k->cpu >= 0 && tem) {
            k->preempcoes++;
            evento_add(s, e->t, e->t, EV_PREEMPCAO, i, k->liberadas - 1, k->cpu);
        }
        if (tem) {
            k->estado = T_PRONTA;
            k->motivo = SUSP_NENHUM;
        } else {
            k->estado = T_SUSPENSA;
            k->motivo = SUSP_PERIODO;
        }
        k->cpu = -1;
        k->quantum_usado = 0;
    }
}

/* Comparação de duas candidatas do escalonador (mesma convenção de
 * sched_comparar: < 0 = x vem antes). Uma aperiódica que disputa por um
 * servidor compete com a prioridade e os critérios 2 a 4 DO SERVIDOR; o
 * critério 1 (estava executando) é dela, ou herdado do servidor (ver
 * preparar_servidores). Duas do mesmo servidor nunca empatam: vai antes a
 * que estava executando, depois a que já estava com ele, depois a ordem da
 * fila. Sem servidor no sistema, a aperiódica sem prazo conta como prazo
 * infinito no critério 2 (e não como prazo 0). */
static int comparar_candidatas(const Estado *e, const Trabalho *tr, int x, int y) {
    const TCB *a = &e->tarefas[x], *b = &e->tarefas[y];
    if (a->prio_ativa != b->prio_ativa) return a->prio_ativa < b->prio_ativa ? -1 : 1;
    int sa = tr[x].srv, sb = tr[y].srv;
    bool ea = a->cpu >= 0 || tr[x].herda >= 0, eb = b->cpu >= 0 || tr[y].herda >= 0;
    if (sa >= 0 && sa == sb) {
        if (ea != eb) return ea ? -1 : 1;
        bool pa = a->servidor >= 0, pb = b->servidor >= 0;
        if (pa != pb) return pa ? -1 : 1;
        return cmp_fila(a, b);
    }
    bool va_esp = sa >= 0 || (tcb_eh_aperiodica(a) && a->prazo <= 0);
    bool vb_esp = sb >= 0 || (tcb_eh_aperiodica(b) && b->prazo <= 0);
    if (!va_esp && !vb_esp) return sched_desempate(a, b);   /* o caso comum: sem cópias */
    /* "vista" de cada uma para o desempate: o servidor dela, com o
     * critério 1 dela (só o sinal de cpu importa) */
    TCB va = sa >= 0 ? e->tarefas[sa] : *a, vb = sb >= 0 ? e->tarefas[sb] : *b;
    va.cpu = ea ? 0 : -1;
    vb.cpu = eb ? 0 : -1;
    if (sa < 0 && va.prazo <= 0) va.prazo = PRIO_SEM_PRAZO;
    if (sb < 0 && vb.prazo <= 0) vb.prazo = PRIO_SEM_PRAZO;
    return sched_desempate(&va, &vb);
}

/* ------------------------------------------------------------ escalonar */

/* O ESCALONADOR: decide quem roda em cada CPU neste tick.
 *
 * Em cada rodada pegamos o grupo das "melhores" tarefas restantes (as que
 * empatam em prioridade E nos critérios 1-4). Se o grupo cabe nas CPUs
 * livres, todas entram e a ordem entre elas não importa. Se não cabe,
 * sorteamos quais entram (critério 5) e marcamos o evento de sorteio. Assim
 * só há sorteio quando ele realmente decide quem executa.
 *
 * Exemplo com 2 CPUs e candidatas A (prio 5), B (prio 5), C (prio 9):
 *   rodada 1: melhor = A; grupo = {A, B} (empatam); cabe nas 2 CPUs -> entram.
 *   C fica de fora (CPUs acabaram). Não houve sorteio.
 * Com 1 CPU: rodada 1 grupo = {A, B}, mas só 1 CPU livre -> sorteia entre A e B. */
static bool escalonar(Simulador *s) {
    Estado *e = &s->atual;
    const Escalonador *esc = sched_obter(e->alg);
    int n = e->n, t = e->t;

    /* Vetores de trabalho (liberados no fim da função):
     *   cand      - índices das tarefas candidatas a executar neste tick
     *   grupo     - empatadas da rodada atual
     *   escolhido - quem ganhou uma CPU
     *   sorteado  - quem ganhou a CPU por sorteio (para marcar no Gantt) */
    /* Projeto B: antes, decide o que cada servidor vai tentar executar (ver
     * preparar_servidores): tr[i].srv = o servidor pelo qual a aperiódica i
     * disputa a CPU, ou -1. */
    Trabalho *tr = xmalloc((size_t)(n ? n : 1) * sizeof *tr);
    if (!preparar_servidores(s, tr)) {
        free(tr);
        return false;
    }

    int *cand = xmalloc((size_t)(n ? n : 1) * sizeof(int));

    /* Candidata = está pronta OU já estava executando, e ainda tem trabalho
     * a fazer (restante > 0). Para cada uma, recalculamos a prioridade com o
     * algoritmo atual (RM, EDF, plugin ou fórmula). Se o escalonador não
     * conseguir (ex.: divisão por zero numa fórmula), nada foi decidido ainda:
     * devolvemos false com o motivo em s->erro, sem inventar uma prioridade.
     * Projeto B: o servidor não é candidato; quem disputa a CPU por ele são
     * as aperiódicas que ele vai executar (tr), com a prioridade dele.
     * Sem nenhum servidor no sistema, a aperiódica/esporádica é candidata com
     * a prioridade dela (ver sim_ha_servidor). O BS também não é candidato: as
     * aperiódicas dele só pegam CPU que sobrar, no fim. */
    bool direto = !sim_ha_servidor(e);
    int nc = 0;
    for (int i = 0; i < n; i++) {
        TCB *k = &e->tarefas[i];
        if (tcb_eh_servidor(k) || (tcb_eh_aperiodica(k) && !direto && tr[i].srv < 0)) continue;
        if ((k->estado == T_PRONTA || k->estado == T_EXECUTANDO) && k->restante > 0) {
            /* Esgotou o quantum no tick anterior: volta para o fim da fila.
             * É a mesma condição do evento "fim de quantum" registrado mais
             * abaixo, mas precisa valer ANTES de calcular as prioridades, para
             * um escalonador que usa fila_desde (Round Robin) já trocar de
             * tarefa neste tick, e não um tick depois. RM e EDF não leem o
             * campo, e o contador quantum_usado continua sendo zerado lá
             * embaixo, como sempre foi. */
            if (k->cpu >= 0 && k->quantum_usado >= e->quantum) k->fila_desde = t;
            if (tr[i].srv >= 0) {
                /* trabalhador de um servidor: disputa com a prioridade dele */
                k->prio_nominal = e->tarefas[tr[i].srv].prio_nominal;
                k->prio_ativa = e->tarefas[tr[i].srv].prio_ativa;
            } else if (prioridade_candidata(esc, k, t, s->erro, sizeof s->erro)) {
                free(cand);
                free(tr);
                return false;
            }
            cand[nc++] = i;
        }
    }
    int *grupo = xmalloc((size_t)(n ? n : 1) * sizeof(int));
    bool *escolhido = xcalloc((size_t)(n ? n : 1), sizeof(bool));
    bool *sorteado = xcalloc((size_t)(n ? n : 1), sizeof(bool));

    int livres = e->ncpus;     /* CPUs ainda sem tarefa nesta rodada          */
    int restantes = nc;        /* candidatas ainda sem decisão                */
    while (livres > 0 && restantes > 0) {
        /* melhor entre os não escolhidos: varredura simples; comparar < 0
         * significa "a vem antes de b" (prioridade ativa + desempate, como
         * sched_comparar; ver comparar_candidatas para os servidores). */
        int melhor = -1;
        for (int j = 0; j < nc; j++) {
            if (escolhido[cand[j]]) continue;
            if (melhor < 0 || comparar_candidatas(e, tr, cand[j], melhor) < 0) melhor = cand[j];
        }
        /* grupo = todas as que empatam COM a melhor (comparar == 0). Projeto
         * B: de cada servidor entra só a primeira aperiódica dele ainda sem
         * CPU (as do mesmo servidor nunca empatam entre si: ver
         * comparar_candidatas); a seguinte disputa na próxima rodada. Assim
         * o sorteio é entre as tarefas e o servidor, e não entre as
         * aperiódicas dele. Ex.: 1 CPU, T1 empatada com o SS1, que tem A1 e
         * A2: o sorteio é T1 x SS1 (meio a meio), e se o SS1 ganha executa
         * A1, a primeira da fila dele, e não A2. */
        int ng = 0;
        for (int j = 0; j < nc; j++) {
            int i = cand[j];
            if (escolhido[i] || comparar_candidatas(e, tr, i, melhor) != 0) continue;
            bool atras = false;   /* outra do mesmo servidor, ainda sem CPU, vem antes dela */
            for (int q = 0; q < nc && tr[i].srv >= 0 && !atras; q++) {
                int x = cand[q];
                atras = x != i && !escolhido[x] && tr[x].srv == tr[i].srv && comparar_candidatas(e, tr, x, i) < 0;
            }
            if (!atras) grupo[ng++] = i;
        }
        if (ng <= livres) {
            /* Cabem todas: nenhuma decisão aleatória necessária. */
            for (int g = 0; g < ng; g++) escolhido[grupo[g]] = true;
            livres -= ng;
            restantes -= ng;
        } else {
            /* Não cabem: critério 5, sorteio. parcial: as
             * `livres` primeiras posições viram uma amostra uniforme do
             * grupo empatado (cada posição g troca com uma posição sorteada
             * entre g e o fim). */
            for (int g = 0; g < livres; g++) {
                int r = g + rng_intervalo(&e->rng, ng - g);
                int tmp = grupo[g];
                grupo[g] = grupo[r];
                grupo[r] = tmp;
                escolhido[grupo[g]] = true;
                sorteado[grupo[g]] = true;
            }
            restantes -= livres;
            livres = 0;
        }
    }

    /* Distribuição das CPUs. Quem já estava numa CPU válida fica nela
     * (evita migração desnecessária); os demais pegam a CPU livre de menor
     * número. Isso é "afinidade": sem ela, o Gantt trocaria as tarefas de
     * CPU à toa e pareceria que há preempção onde não há. */
    bool ocupada[MAX_CPUS] = {false};
    int *nova_cpu = xmalloc((size_t)(n ? n : 1) * sizeof(int));
    for (int i = 0; i < n; i++) nova_cpu[i] = -1;
    /* 1ª passada: mantém quem já estava numa CPU (a aperiódica que continua
     * o trabalho do servidor fica na CPU dele: ver Trabalho). */
    for (int j = 0; j < nc; j++) {
        int i = cand[j];
        int c = e->tarefas[i].cpu >= 0 ? e->tarefas[i].cpu : tr[i].herda;
        if (escolhido[i] && c >= 0 && c < e->ncpus && !ocupada[c]) {
            nova_cpu[i] = c;
            ocupada[c] = true;
        }
    }
    /* 2ª passada: as escolhidas restantes pegam a menor CPU livre. O while
     * termina porque há no máximo `ncpus` escolhidas. */
    for (int j = 0; j < nc; j++) {
        int i = cand[j];
        if (!escolhido[i] || nova_cpu[i] >= 0) continue;
        int c = 0;
        while (ocupada[c]) c++;
        nova_cpu[i] = c;
        ocupada[c] = true;
    }

    /* Aplica a decisão: atualiza estado/CPU de cada candidata e registra os
     * eventos (sorteio, preempção, fim de quantum) para o Gantt. */
    for (int j = 0; j < nc; j++) {
        int i = cand[j];
        TCB *k = &e->tarefas[i];
        if (escolhido[i]) {
            /* Quantum novo se acabou de ganhar a CPU, ou se esgotou o
             * anterior e o escalonador, reavaliando, manteve a tarefa (ela
             * ainda é a de maior prioridade). O evento deixa o fim do
             * quantum visível sem alterar a escolha (steering, ambig. 1). */
            if (k->cpu >= 0 && k->quantum_usado >= e->quantum)
                evento_add(s, t, t, EV_FIM_QUANTUM, i, k->concluidas, k->cpu);
            if (k->cpu < 0 || k->quantum_usado >= e->quantum) k->quantum_usado = 0;
            k->cpu = nova_cpu[i];
            k->estado = T_EXECUTANDO;
            if (sorteado[i] && tr[i].srv >= 0) {
                /* aperiódica por um servidor: quem empatou e foi sorteado é
                 * o servidor (prioridade e critérios dele), então a marca do
                 * sorteio vai na linha dele, onde ele (re)começa a executar */
                TCB *sv = &e->tarefas[tr[i].srv];
                sv->sorteios++;
                evento_add(s, t, t, EV_SORTEIO, tr[i].srv, sv->liberadas - 1, k->cpu);
            } else if (sorteado[i]) {
                k->sorteios++;
                evento_add(s, t, t, EV_SORTEIO, i, k->concluidas, k->cpu);
            }
        } else {
            /* Não foi escolhida. Se estava numa CPU (k->cpu >= 0), perdeu
             * a CPU: isso é uma PREEMPÇÃO. Se estava só esperando, nada
             * muda: continua pronta. */
            if (k->cpu >= 0) {
                if (k->quantum_usado >= e->quantum)
                    evento_add(s, t, t, EV_FIM_QUANTUM, i, k->concluidas, k->cpu);
                k->preempcoes++;
                evento_add(s, t, t, EV_PREEMPCAO, i, k->concluidas, k->cpu);
            }
            k->cpu = -1; //nao tem cpu entao recebe -1
            k->quantum_usado = 0;
            k->estado = T_PRONTA;
        }
    }
    /* Projeto B: quem ganhou a CPU por um servidor fica com ele, o BS usa as
     * CPUs que sobraram e cada servidor fica no estado das suas aperiódicas. */
    distribuir_aperiodicas(s, tr);
    free(tr);
    free(cand);
    free(grupo);
    free(escolhido);
    free(sorteado);
    free(nova_cpu);
    return true;
}

/* Passo 4 para uma aperiódica/esporádica, no instante t+1: fim da ativação
 * (ela sai do servidor) e perda de prazo. Igual ao da periódica, com duas
 * diferenças: o total de ativações é o da tarefa (1, ou o nº de ocorrências)
 * e as perdas são marcadas em ordem com um contador, e não com um bit por
 * ativação, porque uma esporádica pode ter mais de 32 ocorrências. A ordem
 * vale porque as chegadas crescem e o prazo é o mesmo para todas: se a
 * ativação j ainda não venceu, a j+1 também não. */
static void verificar_aperiodica(Simulador *s, int i) {
    Estado *e = &s->atual;
    TCB *k = &e->tarefas[i];
    int t = e->t;
    if (k->estado == T_EXECUTANDO && k->restante == 0) {
        int resp = t + 1 - k->chegada_atual;
        if (resp > k->resposta_max) k->resposta_max = resp;
        k->resposta_soma += resp;
        k->concluidas++;
        evento_add(s, t, t + 1, EV_FIM_ATIVACAO, i, k->concluidas - 1, k->cpu);
        k->servidor = -1;                 /* sai do servidor */
        k->cpu = -1;
        if (k->concluidas >= k->total_ativacoes) {
            k->estado = T_TERMINADA;
            k->termino = t + 1;
            evento_add(s, t, t + 1, EV_TERMINO, i, k->concluidas - 1, -1);
        } else if (k->liberadas > k->concluidas) {
            iniciar_ativacao(k, t + 1);   /* a próxima ocorrência já chegou: volta para a fila */
            k->estado = T_PRONTA;
        } else {
            k->estado = T_SUSPENSA;       /* espera a próxima ocorrência */
            k->motivo = SUSP_PERIODO;
        }
    }
    if (k->estado == T_TERMINADA || k->prazo <= 0) return;   /* prazo 0 = aperiódica sem prazo */
    int j = k->prazos_conferidos > k->concluidas ? k->prazos_conferidos : k->concluidas;
    for (; j < k->liberadas; j++) {
        int deadline = tcb_chegada(k, j) + k->prazo;
        if (deadline > t + 1) break;
        k->deadlines_perdidos++;
        int inst = deadline > t ? deadline : t + 1;
        evento_add(s, t, inst, EV_PRAZO_PERDIDO, i, j, -1);
    }
    k->prazos_conferidos = j;
}

/* Quando a última tarefa que não é servidor termina, os servidores terminam
 * junto (no mesmo instante): não há mais nada para eles executarem. */
static void encerrar_servidores(Simulador *s, int instante) {
    Estado *e = &s->atual;
    if (!todas_terminadas(e)) return;
    for (int i = 0; i < e->n; i++) {
        TCB *k = &e->tarefas[i];
        if (!tcb_eh_servidor(k) || k->estado == T_TERMINADA) continue;
        servidor_soltar_todas(e, i);
        k->estado = T_TERMINADA;
        k->motivo = SUSP_NENHUM;
        k->cpu = -1;
        k->termino = instante;
        evento_add(s, e->t, instante, EV_TERMINO, i, k->liberadas > 0 ? k->liberadas - 1 : 0, -1);
    }
}

/* ------------------------------------------------------------------ tick */

/* Executa UM tick completo (os 5 passos descritos no topo do arquivo).
 * Devolve false se o escalonador falhou no passo 2: aí o tick é DESFEITO
 * (estado, eventos e coluna do Gantt voltam a ser os de antes dele), para que
 * o histórico até o tick anterior continue valendo e o usuário possa voltar
 * no tempo ou trocar de algoritmo e continuar. Para isso guardamos uma cópia
 * do estado antes do tick (a mesma cópia que um snapshot faz). */
static bool executar_tick(Simulador *s) {
    Estado *e = &s->atual;
    int t = e->t;
    Estado antes = {0};
    estado_copiar(&antes, e);
    int nev_antes = s->nev, ncols_antes = s->ncols;
    /* Garante que o rastro do Gantt tem espaço para este tick e para todas
     * as tarefas (uma tarefa pode ter sido adicionada pelo usuário). */
    rastro_ajustar_largura(s, e->n);
    rastro_garantir_coluna(s, t);

    /* 1. Chegadas. Usamos >= (e não ==) para que uma edição de ingresso ou
     * período que "pule" o instante exato não perca a ativação. */
    for (int i = 0; i < e->n; i++) {
        TCB *k = &e->tarefas[i];
        /* Servidor: entrada no sistema e recarga da capacidade. */
        if (tcb_eh_servidor(k)) {
            chegada_servidor(s, i);
            continue;
        }
        /* Aperiódica/esporádica: a ativação entra na fila de aperiódicas
         * (fica PRONTA, mas só um servidor a executa). A próxima ocorrência
         * da esporádica vem da lista do arquivo, não do período. */
        if (tcb_eh_aperiodica(k)) {
            if (k->estado == T_TERMINADA || k->liberadas >= k->total_ativacoes || t < k->proxima_chegada) continue;
            evento_add(s, t, t, EV_CHEGADA, i, k->liberadas, -1);
            k->liberadas++;
            if (k->liberadas < k->total_ativacoes) k->proxima_chegada = tcb_chegada(k, k->liberadas);
            if (k->restante == 0) {
                iniciar_ativacao(k, t);
                if (!suspensa_pelo_usuario(k)) {
                    k->estado = T_PRONTA;
                    k->motivo = SUSP_NENHUM;
                }
            }
            continue;
        }
        /* Terminadas, ou que já liberaram as 10 ativações: nada a fazer. */
        if (k->estado == T_TERMINADA || k->liberadas >= MAX_ATIVACOES) continue;
        if (t < k->proxima_chegada) continue;   /* ainda não é a hora */
        k->chegadas[k->liberadas] = t;          /* anota a hora da chegada */
        evento_add(s, t, t, EV_CHEGADA, i, k->liberadas, -1);
        k->liberadas++;
        k->proxima_chegada += k->periodo;
        /* Se a edição fez a próxima chegada ficar no passado, reancora no
         * tick atual para não chegar atrasadas. */
        if (k->proxima_chegada <= t) k->proxima_chegada = t + k->periodo;
        /* Se a ativação anterior ainda não terminou, esta fica acumulada e
         * começa assim que a anterior acabar */
        if (k->restante == 0) {
            iniciar_ativacao(k, t);
            /* Suspensa pelo usuário continua suspensa (a ativação fica
             * esperando a retomada); a espera pelo período acabou. */
            if (!suspensa_pelo_usuario(k)) {
                k->estado = T_PRONTA;
                k->motivo = SUSP_NENHUM;
            }
        }
    }

    /* 2. Escalonamento: decide quem executa neste tick (função acima). */
    if (!escalonar(s)) {
        estado_copiar(e, &antes);   /* desfaz as chegadas deste tick */
        estado_liberar(&antes);
        s->nev = nev_antes;         /* e os eventos e a coluna do Gantt */
        s->ncols = ncols_antes;
        return false;
    }
    estado_liberar(&antes);

    /* 3. Execução e gravação da coluna do Gantt. Para cada tarefa, o que
     * aconteceu neste tick vira UMA célula do gráfico (cel) + a CPU usada. */
    size_t base = (size_t)t * (size_t)s->largura;   /* início da coluna t */
    for (int i = 0; i < e->n; i++) {
        TCB *k = &e->tarefas[i];
        switch (k->estado) {
        case T_EXECUTANDO:
            s->cpu[base + i] = (signed char)k->cpu;
            k->quantum_usado++;
            if (tcb_eh_servidor(k)) {
                /* A linha do servidor mostra que ele executou neste tick, em
                 * uma ou mais CPUs (a anotada é a de menor número). O gasto
                 * da capacidade é contado nas aperiódicas dele, logo abaixo. */
                s->cel[base + i] = G_SERVIDOR;
            } else if (tcb_eh_aperiodica(k) && k->servidor >= 0) {
                /* Aperiódica por um servidor: desenho próprio, e a célula
                 * guarda o servidor (a linha da CPU mostra "A(SS1)"). Cada
                 * CPU-tick gasta 1 da capacidade GLOBAL do servidor (o BS não
                 * tem); o SS anota o consumo do intervalo ativo, que é o que
                 * volta na recarga. Ex.: SS com capacidade 5 executando A1 e
                 * A2 em 2 CPUs: gasta 2 por tick, e fica com 1 depois de 2
                 * ticks. As horas de CPU do servidor somam as das CPUs. */
                TCB *sv = &e->tarefas[k->servidor];
                s->cel[base + i] = G_APERIODICA;
                s->srv[base + i] = (short)k->servidor;
                k->ticks_exec++;
                k->restante--;
                sv->ticks_exec++;
                if (sv->srv != SRV_BS) {
                    sv->capacidade--;
                    sv->restante = sv->capacidade;
                    if (sv->srv == SRV_SS) sv->ss_consumido++;
                }
            } else {
                /* periódica, ou aperiódica sem servidor no sistema (executa
                 * direto, como uma periódica) */
                s->cel[base + i] = G_EXEC;
                k->ticks_exec++;
                k->restante--;          /* consumiu 1 tick de CPU */
            }
            break;
        case T_PRONTA:
            s->cel[base + i] = G_PRONTA;
            k->ticks_espera++;      /* esperando na fila de prontos */
            break;
        case T_SUSPENSA:
            /* Esperar o próximo período fica vazio no Gantt, como nas
             * figuras do capítulo; preto pontilhado é a suspensão de fato. */
            if (k->motivo == SUSP_USUARIO) {
                s->cel[base + i] = G_SUSPENSA;
                k->ticks_suspensa++;
            }
            break;
        default:
            break;
        }
    }

    /* 4. Verificações no instante t+1 (fim do tick). Ficam depois da
     * execução porque só agora sabemos se a tarefa terminou neste tick. */
    for (int i = 0; i < e->n; i++) {
        TCB *k = &e->tarefas[i];
        if (tcb_eh_servidor(k)) continue;   /* servidor não tem ativação nem prazo próprios */
        if (tcb_eh_aperiodica(k)) {
            verificar_aperiodica(s, i);
            continue;
        }
        if (k->estado == T_EXECUTANDO && k->restante == 0) {
            /* Terminou a ativação. Tempo de resposta = fim - chegada. */
            int resp = t + 1 - k->chegada_atual;
            if (resp > k->resposta_max) k->resposta_max = resp;
            k->resposta_soma += resp;
            k->concluidas++;
            evento_add(s, t, t + 1, EV_FIM_ATIVACAO, i, k->concluidas - 1, k->cpu);
            if (k->concluidas >= MAX_ATIVACOES) {
                /* Era a 10ª: a tarefa periódica "termina" (req. 4.4). */
                k->estado = T_TERMINADA;
                k->termino = t + 1;
                k->cpu = -1;
                evento_add(s, t, t + 1, EV_TERMINO, i, k->concluidas - 1, -1);
            } else if (k->liberadas > k->concluidas) {
                /* Próxima ativação já estava acumulada. Mantemos `cpu` para
                 * que ela conte como "estava executando". */
                iniciar_ativacao(k, t + 1);
                k->estado = T_PRONTA;
            } else {
                /* Nada pendente: espera o próximo período. */
                k->estado = T_SUSPENSA;
                k->motivo = SUSP_PERIODO;
                /* Se a próxima ativação chega agora no instante t+1
                 * (ela só é liberada no passo 1 do próximo tick), a tarefa
                 * continua contando como "estava executando" para o critério
                 * 1, igual ao caso da ativação acumulada acima. */
                if (!(k->liberadas < MAX_ATIVACOES && k->proxima_chegada == t + 1))
                    k->cpu = -1;
            }
        }
        /* O deadline é um instante: a ativação tem que terminar até ele.
         * Se chegamos nele (ou passamos) com trabalho restante, perdeu. A
         * tarefa continua executando até completar a duração (req. 3.3).
         * Verificamos TODAS as ativações pendentes, inclusive as acumuladas
         * que ainda esperam a anterior terminar: assim a perda aparece no
         * instante exato do deadline (req. 2.2), e não só quando a ativação
         * finalmente começa a executar. */
        if (k->estado == T_TERMINADA) continue;
        for (int j = k->concluidas; j < k->liberadas; j++) {
            /* `perdas` é um número usado como vetor de bits: o bit j fica
             * ligado quando a ativação j já foi marcada como perdida, para
             * não marcar duas vezes. (1u << j) cria um número com só o bit j. */
            unsigned bit = 1u << j;
            int deadline = k->chegadas[j] + k->prazo;
            if ((k->perdas & bit) || deadline > t + 1) continue;
            k->perdas |= bit;
            k->deadlines_perdidos++;
            /* deadline < t+1 só acontece se o prazo foi reduzido por edição
             * para um instante que já passou: aí a perda é detectada agora. */
            int inst = deadline > t ? deadline : t + 1;
            evento_add(s, t, inst, EV_PRAZO_PERDIDO, i, j, -1);
        }
    }
    encerrar_servidores(s, t + 1);

    /* 5. O relógio avança e vemos se acabou tudo. */
    e->t++;
    e->fim = todas_terminadas(e);
    return true;
}

/* ------------------------------------------------------------- navegação */

/* Avança 1 tick. Se esse tick JÁ foi simulado antes (o usuário voltou com
 * `p`), não recalcula: só recarrega o snapshot guardado. Isso garante que
 * voltar e avançar dá exatamente o mesmo resultado, inclusive nos sorteios. */
bool sim_avancar(Simulador *s) {
    s->erro[0] = '\0';
    if (s->atual.fim) return false;
    int t = s->atual.t;
    if (s->historico && t + 1 < s->nsnaps) {
        hist_carregar(s, t + 1);   /* já simulado: só reaplica o snapshot */
        return true;
    }
    /* O escalonador falhou: o motivo está em s->erro e o estado é o do
     * instante t (o tick foi desfeito), então não há snapshot novo. */
    if (!executar_tick(s)) return false;
    hist_gravar(s);
    return true;
}

/* Volta 1 tick: o relógio recua porque `atual` passa a ser o snapshot do
 * instante anterior. Sem histórico (modo completo) não há como voltar. */
bool sim_voltar(Simulador *s) {
    if (!s->historico || s->atual.t == 0) return false;
    hist_carregar(s, s->atual.t - 1);
    return true;
}

/* Vai para o instante t (para frente ou para trás). Para trás é só carregar
 * o snapshot; para frente simula tick a tick até lá (ou até acabar). */
int sim_ir_para(Simulador *s, int t) {
    if (t < 0) t = 0;
    if (s->historico && t < s->nsnaps) {
        hist_carregar(s, t);
        return t;
    }
    while (s->atual.t < t && sim_avancar(s)) {}
    return s->atual.t;
}

/* "Bloqueado" = ainda há tarefas por terminar, mas TODAS estão suspensas
 * pelo usuário: nada vai progredir sozinho. Sem esta checagem o "rodar até o
 * fim" ficaria em laço infinito. Tarefas esperando o período não contam,
 * pois voltam sozinhas. */
bool sim_bloqueado(const Estado *e) {
    bool alguma = false;
    for (int i = 0; i < e->n; i++) {
        EstadoTarefa st = e->tarefas[i].estado;
        /* Servidor não conta: ele só termina junto com as outras (ver
         * todas_terminadas), então nunca é ele que faz a simulação andar. */
        if (st == T_TERMINADA || tcb_eh_servidor(&e->tarefas[i])) continue;
        /* Quem espera o período volta sozinha; só o usuário trava a tarefa. */
        if (!suspensa_pelo_usuario(&e->tarefas[i])) return false;
        alguma = true;
    }
    return alguma;
}

/* Roda até todas terminarem. Devolve NULL se deu certo, ou o motivo de ter
 * parado (para a interface mostrar ao usuário). */
const char *sim_rodar_ate_fim(Simulador *s) {
    /* Se já existe futuro gravado, pula direto para o fim dele. */
    if (s->historico && s->nsnaps > 0) hist_carregar(s, s->nsnaps - 1);
    while (!s->atual.fim) {
        if (sim_bloqueado(&s->atual))
            return "todas as tarefas restantes estão suspensas; retome alguma para continuar";
        if (s->atual.t >= LIMITE_TICKS) return "limite de segurança de ticks atingido";
        if (!sim_avancar(s)) return s->erro;   /* o escalonador falhou neste tick */
    }
    return NULL;
}

/* Edição de estado em qualquer passo (req. 3.4): protocolo em 3 etapas.
 *   1. sim_preparar_edicao: joga fora o "futuro" (snapshots, colunas do
 *      Gantt e eventos depois do instante atual), pois deixa de valer;
 *   2. a interface altera s->atual;
 *   3. sim_concluir_edicao: grava o estado editado como o novo snapshot.
 * É o comportamento de um debugger: editar no passado reescreve o futuro. */
void sim_preparar_edicao(Simulador *s) {
    hist_truncar(s, s->atual.t);
}

void sim_concluir_edicao(Simulador *s) {
    encerrar_servidores(s, s->atual.t);   /* a edição pode ter encerrado a última tarefa */
    s->atual.fim = todas_terminadas(&s->atual);
    hist_gravar(s);
}

/* Acrescenta uma tarefa durante a simulação. realloc pode mover o vetor de
 * lugar, por isso ninguém guarda ponteiros para TCBs (só índices). */
void sim_adicionar_tarefa(Simulador *s, const TarefaCfg *t) {
    Estado *e = &s->atual;
    e->tarefas = xrealloc(e->tarefas, (size_t)(e->n + 1) * sizeof(TCB));
    tcb_iniciar(&e->tarefas[e->n], t);
    e->n++;
    rastro_ajustar_largura(s, e->n);
}

/* --------------------------------------------------------------- consultas */

/* O rastro do Gantt é uma tabela guardada num vetor 1D: a célula da tarefa
 * `tarefa` no tick `tick` fica em [tick * largura + tarefa] (largura =
 * número de tarefas). Fora dos limites devolvemos "vazio"/-1. */
CelulaGantt sim_celula(const Simulador *s, int tick, int tarefa) {
    if (tick < 0 || tick >= s->ncols || tarefa >= s->largura) return G_VAZIO;
    return (CelulaGantt)s->cel[(size_t)tick * s->largura + tarefa];
}

int sim_cpu_celula(const Simulador *s, int tick, int tarefa) {
    if (tick < 0 || tick >= s->ncols || tarefa >= s->largura) return -1;
    return s->cpu[(size_t)tick * s->largura + tarefa];
}

/* Linha das CPUs no Gantt: o rastro guarda "qual CPU a tarefa i usou"; aqui
 * é o inverso, "quem usou a CPU c". Com servidores, a CPU mostra a
 * aperiódica (é o código dela que roda) e o servidor dela sai à parte por
 * sim_servidor_cpu. A linha do servidor anota só uma CPU (a de menor número
 * entre as que ele usou), por isso ela nunca é a ocupante. */
int sim_ocupante_cpu(const Simulador *s, int tick, int c) {
    for (int i = 0; i < s->atual.n; i++)
        if (sim_cpu_celula(s, tick, i) == c && sim_celula(s, tick, i) != G_SERVIDOR) return i;
    return -1;
}

/* O servidor que executou a aperiódica da CPU c no tick (-1 = nenhum: a CPU
 * estava livre ou executou uma tarefa sem servidor). */
int sim_servidor_cpu(const Simulador *s, int tick, int c) {
    int quem = sim_ocupante_cpu(s, tick, c);
    if (quem < 0 || sim_celula(s, tick, quem) != G_APERIODICA) return -1;
    return s->srv[(size_t)tick * s->largura + quem];
}

/* Para os detalhes do servidor (comando `t` e painel da janela). Ex.: SS1
 * executando A1 e A2 em 2 CPUs: com executando = true, buf = "A1, A2". */
int sim_aperiodicas_servidor(const Estado *e, int sv, bool executando, char *buf, size_t tam) {
    int m = 0;
    size_t usado = 0;
    if (tam) buf[0] = '\0';
    for (int i = 0; i < e->n; i++) {
        const TCB *a = &e->tarefas[i];
        if (!tcb_eh_aperiodica(a) || a->servidor != sv || (a->estado == T_EXECUTANDO) != executando) continue;
        if (usado < tam) {
            int w = snprintf(buf + usado, tam - usado, "%s%s", m ? ", " : "", a->id);
            if (w > 0) usado += (size_t)w;
        }
        m++;
    }
    return m;
}

/* O usuário digita o ID da tarefa; internamente usamos o índice no vetor.
 * Esta função traduz um no outro e devolve o ÍNDICE, -1 se não existe:
 * nunca um id, porque nenhum valor de id serve de "nenhuma tarefa". A busca
 * usa id_iguais, então "t0" acha a tarefa "T0" e "01" acha a "1". */
int sim_indice(const Estado *e, const char *id) {
    for (int i = 0; i < e->n; i++)
        if (id_iguais(e->tarefas[i].id, id)) return i;
    return -1;
}

/* true se todos os ids do estado atual são inteiros: decide se os rótulos
 * saem "T<id>" ou crus (ver id_rotulo). É calculado sempre a partir do
 * estado atual porque uma tarefa de id texto pode ser adicionada durante a
 * simulação (e some de novo se o usuário voltar para antes dela). */
bool sim_ids_inteiros(const Estado *e) {
    for (int i = 0; i < e->n; i++)
        if (!id_eh_inteiro(e->tarefas[i].id, NULL)) return false;
    return true;
}

/* Utilização do processador: U = soma de C/P (duração / período). Se U > 1
 * numa CPU só, é impossível cumprir todos os prazos. */
double sim_utilizacao(const Estado *e) {
    double u = 0;
    for (int i = 0; i < e->n; i++) {
        const TCB *k = &e->tarefas[i];
        u += tarefa_utilizacao(k->tipo, k->srv, k->duracao, k->periodo);   /* aperiódica (período 0) não divide por zero */
    }
    return u;
}

/* As tarefas do estado atual no formato do teste de escalonabilidade (ver
 * teste_calcular em config.c). As que já terminaram ficam de fora: não usam
 * mais CPU, então não pesam para uma tarefa nova que entra agora. O limite do
 * RM (que ficava aqui como sim_limite_rm) passou para limite_rm, em config.c,
 * porque o teste também roda na carga do arquivo. */
ItemTeste *sim_itens_teste(const Estado *e, int *n) {
    ItemTeste *v = xmalloc((size_t)(e->n ? e->n : 1) * sizeof *v);
    int m = 0;
    for (int i = 0; i < e->n; i++) {
        const TCB *k = &e->tarefas[i];
        if (k->estado != T_TERMINADA) v[m++] = (ItemTeste){k->tipo, k->srv, k->duracao, k->periodo, k->prazo, k->id};
    }
    *n = m;
    return v;
}

/* Teste para a tarefa `t` entrar durante a simulação ("+ tarefa"), contra
 * as que ainda não terminaram, com o algoritmo e as CPUs do instante atual. */
const char *sim_admitir_tarefa(const Estado *e, const TarefaCfg *t, char *buf, size_t tam) {
    int n;
    ItemTeste *v = sim_itens_teste(e, &n);
    const char *m = teste_admitir(v, n, (ItemTeste){t->tipo, t->srv, t->duracao, t->periodo, t->prazo, t->id}, e->alg, e->ncpus, buf, tam);
    free(v);
    return m;
}

/* ===========================================================================
 * Seção history.c (originalmente src/core/history.c)
 * =========================================================================== */
/*
 * history.c - histórico de estados (avançar/retroceder) e rastro do Gantt.
 *
 * Decisão: guardamos um snapshot COMPLETO por tick em vez de "desfazer"
 * operações. É o jeito mais simples de garantir que voltar e avançar dá
 * exatamente o mesmo resultado, inclusive nos sorteios (o estado do gerador
 * aleatório está no snapshot). O custo é n_tarefas * sizeof(TCB) por tick,
 * desprezível nos tamanhos de simulação deste trabalho.
 *
 * Editar o estado num instante passado invalida o que veio depois, como
 * num debugger: snapshots, colunas do Gantt e eventos futuros são
 * descartados e a simulação segue a partir do estado editado.
 *
 * Este arquivo guarda TRÊS coisas diferentes, cada uma com seu papel:
 *   1. snaps[t]  - o estado completo do sistema no instante t (para voltar);
 *   2. cel/cpu   - o "rastro": o que cada tarefa fez em cada tick (para o
 *                  Gantt). Fica à parte para o gráfico não depender de reler
 *                  snapshots;
 *   3. ev        - a lista de eventos (chegadas, perdas de prazo, ...).
 */

/* =========================================================================
 * 1. GERENCIAMENTO DE SNAPSHOTS (Fotografias da Memória por Tick)
 * ========================================================================= */

//Realiza uma cópia profunda (deep copy) de uma estrutura de Estado 'src' para 'dst'.
//Como o TCB não possui ponteiros internos dinâmicos próprios, um simples memcpy do
//vetor de TCBs é suficiente para clonar o estado inteiro com extrema eficiência.
//O id (texto) é um vetor fixo dentro do TCB, então vai junto no memcpy, sem strdup/free.
void estado_copiar(Estado *dst, const Estado *src) {
    TCB *buf = dst->tarefas;     /* guarda o vetor que o destino já tinha   */
    int cap_antiga = dst->n;
    *dst = *src;                  /* copia os campos simples (t, rng, ...)  */
    /* Reaproveita o vetor de destino se já tiver o tamanho certo. */
    if (cap_antiga != src->n || !buf) buf = xrealloc(buf, (size_t)(src->n ? src->n : 1) * sizeof(TCB));
    if (src->n) memcpy(buf, src->tarefas, (size_t)src->n * sizeof(TCB));    // Clona o vetor de TCBs da origem para o destino usando memcpy()
    dst->tarefas = buf;           /* o `*dst = *src` tinha sobrescrito isto */
}

//Libera a memória dinâmica alocada para o vetor de TCBs contido dentro de uma estrutura Estado
void estado_liberar(Estado *e) {
    free(e->tarefas);
    e->tarefas = NULL;
    e->n = 0;
}

//Grava o estado atual da simulação (s->atual) na pilha de snapshots no índice 't'.
//Expande a capacidade da pilha dobrando seu tamanho para manter o custo de gravação constante (O(1) amortizado).
void hist_gravar(Simulador *s) {
    if (!s->historico) return;    /* modo completo: não guardamos nada      */
    int t = s->atual.t;
    if (t >= s->capsnaps) {
        int nova = s->capsnaps ? s->capsnaps * 2 : 256;
        while (nova <= t) nova *= 2;
        s->snaps = xrealloc(s->snaps, (size_t)nova * sizeof(Estado));
        /* A parte nova precisa vir zerada: estado_copiar espera que o
         * ponteiro `tarefas` antigo seja NULL ou válido, nunca lixo. */
        memset(s->snaps + s->capsnaps, 0, (size_t)(nova - s->capsnaps) * sizeof(Estado));    // Zera a nova área alocada de memória usando memset()
        s->capsnaps = nova;
    }
    estado_copiar(&s->snaps[t], &s->atual);    // Clona o estado corrente no snapshot do tick 't' usando estado_copiar()
    if (t + 1 > s->nsnaps) s->nsnaps = t + 1;
}

//Trunca o histórico da simulação a partir do instante 't' após uma edição dinâmica. 
//Libera os snapshots futuros (ticks > t) e remove os eventos/colunas do Gantt gerados no futuro descartado.
void hist_truncar(Simulador *s, int t) {
    if (s->historico) {
        for (int k = t + 1; k < s->nsnaps; k++) 
            estado_liberar(&s->snaps[k]);    // Libera a memória de cada snapshot futuro usando estado_liberar()
        if (s->nsnaps > t + 1) s->nsnaps = t + 1;
    }
    /* Colunas >= t e eventos gerados em ticks >= t pertencem ao futuro.
     * Para os eventos fazemos uma compactação in-place: copiamos para a
     * frente só os que ficam (índice j) e depois ajustamos o total. */
    if (s->ncols > t) s->ncols = t;
    int j = 0;
    for (int i = 0; i < s->nev; i++)
        if (s->ev[i].tick < t) s->ev[j++] = s->ev[i];
    s->nev = j;
}

//Restaura o estado da simulação (s->atual) a partir do snapshot gravado no instante 't' (operação de Undo/Ir para).
void hist_carregar(Simulador *s, int t) {
    estado_copiar(&s->atual, &s->snaps[t]);
}

/* =========================================================================
 * 2. GERENCIAMENTO DO RASTRO GRÁFICO (Matrizes do Gantt)
 * ========================================================================= */

//Garante a alocação de espaço para a coluna correspondente ao 'tick' nas matrizes 
//do Gráfico de Gantt e limpa as células (marcando como vazia e sem CPU alocada).
void rastro_garantir_coluna(Simulador *s, int tick) {
    if (tick >= s->capcols) {
        int nova = s->capcols ? s->capcols * 2 : 256;
        while (nova <= tick) nova *= 2;
        size_t w = (size_t)(s->largura ? s->largura : 1);
        s->cel = xrealloc(s->cel, (size_t)nova * w);    // Redimensiona o vetor dinâmico de células usando xrealloc()
        s->cpu = xrealloc(s->cpu, (size_t)nova * w);
        s->srv = xrealloc(s->srv, (size_t)nova * w * sizeof(short));
        s->ncpus_col = xrealloc(s->ncpus_col, (size_t)nova);
        s->capcols = nova;
    }
    size_t w = (size_t)s->largura;
    memset(s->cel + (size_t)tick * w, G_VAZIO, w);
    memset(s->cpu + (size_t)tick * w, -1, w);
    memset(s->srv + (size_t)tick * w, -1, w * sizeof(short));   /* bytes 0xFF: cada short fica -1 */
    /* Guardamos quantas CPUs existiam NESTE tick: o usuário pode mudar a
     * quantidade durante a simulação, e o Gantt antigo precisa lembrar. */
    s->ncpus_col[tick] = (unsigned char)s->atual.ncpus;
    if (tick + 1 > s->ncols) s->ncols = tick + 1;
}

//Reorganiza as matrizes 2D do rastro do Gantt quando uma nova tarefa é adicionada.
//Como o layout da matriz é 'tick * largura + tarefa', alterar a largura exige reestruturar 
//e copiar o conteúdo linha por linha em novos blocos de memória.
void rastro_ajustar_largura(Simulador *s, int largura) {
    if (largura <= s->largura) return;
    /* Refaz o layout: as colunas antigas ganham G_VAZIO para a tarefa nova
     * (ela ainda não existia naqueles ticks). */
    size_t cap = (size_t)(s->capcols ? s->capcols : 1);
    unsigned char *cel = xmalloc(cap * (size_t)largura);
    signed char *cpu = xmalloc(cap * (size_t)largura);
    short *srv = xmalloc(cap * (size_t)largura * sizeof(short));
    memset(cel, G_VAZIO, cap * (size_t)largura);
    memset(cpu, -1, cap * (size_t)largura);
    memset(srv, -1, cap * (size_t)largura * sizeof(short));
    for (int t = 0; t < s->ncols; t++) {
        memcpy(cel + (size_t)t * largura, s->cel + (size_t)t * s->largura, (size_t)s->largura);
        memcpy(cpu + (size_t)t * largura, s->cpu + (size_t)t * s->largura, (size_t)s->largura);
        memcpy(srv + (size_t)t * largura, s->srv + (size_t)t * s->largura, (size_t)s->largura * sizeof(short));
    }
    free(s->cel);
    free(s->cpu);
    free(s->srv);
    s->cel = cel;
    s->cpu = cpu;
    s->srv = srv;
    s->ncpus_col = xrealloc(s->ncpus_col, cap);
    s->capcols = (int)cap;
    s->largura = largura;
}

/* =========================================================================
 * 3. REGISTRO DE EVENTOS
 * ========================================================================= */

//Adiciona um novo evento ocorrido (chegada, fim de ativação, perda de prazo, sorteio) ao vetor dinâmico de eventos da simulação.
void evento_add(Simulador *s, int tick, int instante, TipoEvento tipo, int tarefa, int ativ, int cpu) {
    if (s->nev == s->capev) {
        s->capev = s->capev ? s->capev * 2 : 256;
        s->ev = xrealloc(s->ev, (size_t)s->capev * sizeof(Evento));
    }
    s->ev[s->nev++] = (Evento){tick, instante, tipo, tarefa, ativ, cpu, -1};   /* aux: quem precisa preenche depois */
}

/* ===========================================================================
 * Seção edicao.c (originalmente src/core/edicao.c)
 * =========================================================================== */
/*
 * edicao.c - regras de alteração de tarefas (ver sim.h, seção edicao.h).
 */

/* =========================================================================
 * 1. FUNÇÕES DE VALIDAÇÃO (Regras para aceitar ou recusar edições)
 * ========================================================================= */

//Valida se um número inteiro 'v' é estritamente positivo (> 0). 
//É usada para verificar campos como duração e prazo relativo da tarefa. 
//Retorna NULL se o valor for válido, ou a mensagem de erro caso seja <= 0
const char *valida_positivo(int v) {
    return v > 0 ? NULL : "o valor deve ser maior que zero";
}

//Valida o novo período de uma tarefa PERIÓDICA ou de um servidor (edição).
//Recusa 0 e negativos: eles mudariam o tipo da tarefa (aperiódica/esporádica), e o tipo não muda depois de criada.
//Retorna NULL se for válido (> 0), ou o motivo da recusa caso contrário.
const char *valida_periodo(int v) {
    if (v == 0) return "período 0 tornaria a tarefa aperiódica; o tipo de uma tarefa não muda depois de criada "
                       "(para uma aperiódica, adicione uma tarefa nova)";
    if (v < 0) return "período negativo tornaria a tarefa esporádica; o tipo de uma tarefa não muda depois de "
                      "criada (para uma esporádica, adicione uma tarefa nova)";
    return NULL;
}

//Valida se o instante de primeiro ingresso da tarefa não é menor que o tick atual 'min'. 
//Impede que o usuário tente configurar o ingresso de uma tarefa para um momento no passado.
//Retorna NULL se for válido, ou formata uma mensagem de erro se v < min.
const char *valida_ingresso(int v, int min) {
    static char buf[128];
    if (v >= min) return NULL;
    snprintf(buf, sizeof buf, "o valor deve ser >= %d (não dá para chegar no passado)", min);
    return buf;
}

//Verifica se o ID 'v' informado para a tarefa é único, ou seja, se já não pertence a outra tarefa.
//Percorre o vetor 'ids' ignorando a própria tarefa em edição (índice 'proprio', -1 = tarefa nova).
//"Já pertence" é id_iguais, a mesma regra do arquivo: "t1" repete "T1" e "01" repete "1".
//Retorna NULL se for único, ou a mensagem de erro especificando que o ID já está em uso.
const char *valida_id(const char *v, const char *const *ids, int n, int proprio) {
    static char buf[2 * ID_MAX + 160];
    for (int i = 0; i < n; i++)
        if (i != proprio && id_iguais(ids[i], v)) {
            if (!strcmp(ids[i], v))
                snprintf(buf, sizeof buf, "já existe uma tarefa com id %s", v);    // Formata a mensagem de aviso de ID duplicado usando snprintf()
            else
                snprintf(buf, sizeof buf, "o id %s é o mesmo que o id %s, que já existe (ids não diferenciam "
                         "maiúsculas de minúsculas, e números valem pelo valor: 01 = 1)", v, ids[i]);
            return buf;
        }
    return NULL;
}

/* =========================================================================
 * 2. FUNÇÕES DE APLICAÇÃO DE EDIÇÃO (Alteram o TCB e recalculam dependências)
 * ========================================================================= */

//Aplica um novo valor de período 'v' na tarefa 'k' e recalcula o instante exato 
//em que a próxima ativação da tarefa deve ser liberada na simulação.
void edicao_periodo(TCB *k, int v) {
    k->periodo = v;
    /* Servidor: `liberadas` conta períodos (não há chegadas[] além do 0); o
     * próximo período (a próxima recarga do PS/DS) conta do início do atual. */
    if (tcb_eh_servidor(k)) {
        if (k->liberadas > 0) k->proxima_chegada = k->chegada_atual + v;
        return;
    }
    if (k->liberadas > 0 && k->liberadas < MAX_ATIVACOES)
        k->proxima_chegada = k->chegadas[k->liberadas - 1] + v;
}

//Projeto B: só tarefas periódicas e servidores têm período editável. Aperiódica não tem período,
//e o |período| da esporádica é o intervalo mínimo, conferido na carga contra as ocorrências (que não mudam).
//Retorna NULL se o período da tarefa pode ser editado, ou o motivo.
const char *valida_periodo_editavel(const TCB *k) {
    if (k->tipo == TIPO_APERIODICA) return "a tarefa é aperiódica: não tem período (chega uma vez, no ingresso)";
    if (k->tipo == TIPO_ESPORADICA)
        return "a tarefa é esporádica: o |período| é o intervalo mínimo entre as ocorrências, conferido na carga "
               "contra a lista de ocorrências, e não muda durante a simulação";
    return NULL;
}

//Muda a duração; no servidor a duração é a capacidade cheia: a capacidade que resta não pode passar dela.
void edicao_duracao(TCB *k, int v) {
    k->duracao = v;
    if (tcb_eh_servidor(k) && k->capacidade > v) {
        k->capacidade = v;
        k->restante = v;
    }
}

//Valida um novo prazo para a tarefa 'k'. Na aperiódica, 0 quer dizer "sem prazo" (resposta do professor); nas outras o prazo tem de ser > 0.
const char *valida_prazo(const TCB *k, int v) {
    if (k->tipo == TIPO_APERIODICA) return v >= 0 ? NULL : "o prazo deve ser >= 0 (0 = sem prazo)";
    return valida_positivo(v);
}

//Aplica um novo prazo relativo 'v' na tarefa 'k'. Se a tarefa estiver com uma ativação em andamento (restante > 0), reajusta imediatamente o seu deadline absoluto.
//Prazo 0 (aperiódica sem prazo): não há deadline, como em iniciar_ativacao.
void edicao_prazo(TCB *k, int v) {
    k->prazo = v;
    if (k->restante > 0) k->deadline_abs = v > 0 ? k->chegada_atual + v : -1;
}

//Aplica um novo instante de ingresso inicial 'v' na tarefa 'k'. Esta função só deve ser chamada para tarefas que ainda não ingressaram no sistema.
void edicao_ingresso(TCB *k, int v) {
    k->ingresso = v;
    k->proxima_chegada = v;
    /* esporádica: as ocorrências são relativas ao ingresso, então a 1ª muda junto */
    if (k->tipo == TIPO_ESPORADICA && k->total_ativacoes > 0) k->proxima_chegada = v + k->ocorrencias[0];
}

//Alterna a tarefa 'k' entre o estado suspenso manualmente pelo usuário (SUSP_USUARIO) e o seu estado normal de execução/espera. 
//Se já estiver suspensa pelo usuário, restaura o estado correto (T_PRONTA, T_NOVA ou T_SUSPENSA por período).
void edicao_alternar_suspensao(TCB *k) {
    if (suspensa_pelo_usuario(k)) {
        /* Volta para onde estaria se não tivesse sido suspensa: com
         * ativação pendente, pronta; antes do ingresso, nova; senão,
         * esperando o próximo período. */
        if (k->restante > 0) {
            k->estado = T_PRONTA;
            k->motivo = SUSP_NENHUM;
        } else if (k->liberadas == 0) {
            k->estado = T_NOVA;
            k->motivo = SUSP_NENHUM;
        } else {
            k->estado = T_SUSPENSA;
            k->motivo = SUSP_PERIODO;
        }
    } else {
        k->estado = T_SUSPENSA;
        k->motivo = SUSP_USUARIO;
        k->cpu = -1;
    }
}

//Força o encerramento antecipado da tarefa 'k' no instante 't', definindo seu estado como T_TERMINADA e registrando o instante de término.
void edicao_encerrar(TCB *k, int t) {
    k->estado = T_TERMINADA;
    k->motivo = SUSP_NENHUM;
    k->restante = 0;
    k->cpu = -1;
    k->termino = t;
}
