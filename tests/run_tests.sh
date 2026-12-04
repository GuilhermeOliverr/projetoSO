#!/bin/sh
# run_tests.sh - bateria de testes do simulador (rode com `make test`).
#
# Por que existe: o enunciado diz que falhar ao carregar um arquivo válido
# inviabiliza a defesa (req. 3.3.7). Então todo arquivo em tests/validos
# precisa carregar E simular, todo arquivo em tests/invalidos precisa ser
# recusado com uma mensagem de erro, e os exemplos do capítulo 2 precisam
# dar o mesmo escalonamento das figuras.

cd "$(dirname "$0")/.." || exit 1
BIN=./projetoSO
TMP=$(mktemp -d)
trap 'rm -rf "$TMP"' EXIT
falhas=0
total=0

ok()    { total=$((total + 1)); printf '  ok    %s\n' "$1"; }
falha() { total=$((total + 1)); falhas=$((falhas + 1)); printf '  FALHA %s\n' "$1"; if [ -n "$2" ]; then printf '        %s\n' "$2"; fi; return 0; }

echo "== Arquivos válidos: devem carregar e simular até o fim"
for f in tests/validos/*.txt tests/testeProf/*.txt; do
    if ! $BIN "$f" --validar --sem-cor > "$TMP/out" 2>&1; then
        falha "$f (validar)" "$(grep erro "$TMP/out" | head -3)"
        continue
    fi
    if $BIN "$f" --modo completo --sem-cor --saida "$TMP/g.svg" > "$TMP/out" 2>&1 \
        && grep -q '</svg>' "$TMP/g.svg"; then
        ok "$f"
    else
        falha "$f (simular)" "$(grep erro "$TMP/out" | head -3)"
    fi
done

echo "== Arquivos inválidos: devem ser recusados com o motivo"
for f in tests/invalidos/*.txt; do
    if $BIN "$f" --validar --sem-cor > "$TMP/out" 2>&1; then
        falha "$f" "foi aceito, mas deveria dar erro"
    elif grep -q 'erro:' "$TMP/out"; then
        ok "$f: $(grep 'erro:' "$TMP/out" | head -1 | sed 's/^erro: //' | cut -c1-90)"
    else
        falha "$f" "recusado sem mensagem de erro"
    fi
done
for f in tests/nao_existe.txt tests; do
    if $BIN "$f" --validar --sem-cor > "$TMP/out" 2>&1; then
        falha "caminho '$f'" "foi aceito"
    else
        ok "caminho '$f': $(head -1 "$TMP/out" | cut -c1-90)"
    fi
done

# Executa em modo completo e devolve a saída em texto. Os testes do Projeto A
# conferem a mecânica do escalonador com conjuntos sobrecarregados de
# propósito (ex.: figura 2.6 com RM, U = 100%), então rodam com --sem-teste:
# sem ele, o teste de escalonabilidade da parte B recusaria a tarefa que
# provoca a sobrecarga. Os testes da parte B usam roda_b, com o teste ligado.
roda() { $BIN "$1" --modo completo --texto --sem-cor --sem-teste --saida "$TMP/g.svg" ${2:+"$@"} 2>&1; }
roda_b() { $BIN "$1" --modo completo --texto --sem-cor --saida "$TMP/g.svg" 2>&1; }

echo "== Avisos"
# Projeto B (resposta do professor): sem nenhum servidor no arquivo, a
# aperiódica e a esporádica disputam a CPU direto com as periódicas. No RM a
# esporádica usa o intervalo mínimo como período, a aperiódica com prazo usa
# o prazo, e a sem prazo fica com a menor prioridade.
roda_b tests/validos/08_com_aperiodica.txt > "$TMP/out"
! grep -q 'impedida' "$TMP/out" && grep -q 'CPU0: \[0,2)T1 \[2,3)T2 \[3,4)T3 \[4,8)T2' "$TMP/out" \
    && ok "sem servidor: a aperiódica 2 (prazo 20) disputa a CPU direto, com o prazo como prioridade" \
    || falha "aperiódica sem servidor deveria executar direto" "$(grep -E 'impedida|CPU0:' "$TMP/out" | head -2 | cut -c1-120)"
roda_b tests/validos/29_sem_servidor_disputa_direto.txt > "$TMP/out"
grep -q 'CPU0: \[0,1)E \[1,2)B \[2,4)T1 \[4,7)A \[7,10)desligada \[10,12)T1 \[12,13)E' "$TMP/out" \
    && ok "sem servidor (RM): esporádica (intervalo 5), aperiódica com prazo 4, periódica (10) e aperiódica sem prazo por último" \
    || falha "disputa direta sem servidor" "$(grep 'CPU0:' "$TMP/out" | cut -c1-120)"
printf 'RM;2;1\nT1;E74C3C;0;5;10;10\nE;1ABC9C;0;4;-5;5;0,5\n' > "$TMP/esp.txt"
roda_b "$TMP/esp.txt" > "$TMP/out"
grep -q 'tarefa E impedida de ser escalonada: com ela a utilização seria U = 1.300' "$TMP/out" \
    && ok "sem servidor: a esporádica entra no teste como periódica (U = 0,5 + 4/5 = 1,3)" \
    || falha "teste da esporádica sem servidor" "$(grep impedida "$TMP/out" | head -1 | cut -c1-120)"
# Resposta do professor: prazo 0 na aperiódica = sem deadline (não é erro).
# Na esporádica, 0 vale como o prazo vazio: o intervalo mínimo.
roda_b tests/validos/28_prazo_zero_aperiodica_e_esporadica.txt > "$TMP/out"
grep -q "campo 'prazo' = 0; a tarefa aperiódica A fica sem prazo" "$TMP/out" \
    && grep -q "campo 'prazo' = 0; usando o intervalo mínimo |periodo| (10) como prazo" "$TMP/out" \
    && grep -q 't=6 A término' "$TMP/out" \
    && ok "prazo 0: aperiódica sem prazo e esporádica com o intervalo mínimo; o arquivo carrega" \
    || falha "prazo 0 na aperiódica/esporádica" "$(grep -E 'prazo|erro' "$TMP/out" | head -3)"

echo "== Teste de escalonabilidade antes de aceitar a tarefa (parte B, req. 3)"
# Figura 2.6 com RM: U = 0,5 + 0,5 = 1,0 passa do limite de Liu & Layland
# para n = 2 (0,828). A tarefa 2 é impedida, com U, limite e algoritmo.
roda_b exemplos/fig2_6_rm.txt > "$TMP/out"
grep -q 'tarefa 2 impedida de ser escalonada: com ela a utilização seria U = 1.000, acima do limite 0.828 (RM.*algoritmo RM' "$TMP/out" \
    && ok "RM, U = 1,000 > 0,828: tarefa 2 impedida, com U, limite e algoritmo no aviso" \
    || falha "teste de escalonabilidade do RM" "$(grep impedida "$TMP/out" | head -1)"
roda_b exemplos/fig2_6_edf.txt > "$TMP/out"
grep -q 'impedida' "$TMP/out" && falha "EDF com U = 1 deveria passar (U <= 1)" || ok "EDF, U = 1,000 <= 1: as duas tarefas aceitas"
roda exemplos/fig2_6_rm.txt > "$TMP/out"
grep -q 'impedida' "$TMP/out" && falha "--sem-teste deveria aceitar todas" || ok "--sem-teste aceita todas (sobrecarga do Projeto A)"
roda_b tests/validos/26_esporadica_acima_da_capacidade.txt > "$TMP/out"
grep -q 'tarefa E impedida de ser escalonada: as esporádicas pediriam, no pior caso, U = 0.600.*limite = 0.100' "$TMP/out" \
    && ok "esporádica que pede mais (3/5) do que o servidor oferece (1/10) é impedida" \
    || falha "teste da esporádica contra a capacidade dos servidores" "$(grep impedida "$TMP/out" | head -1)"
# X: periódica (Enter no tipo), C = 50, P = 100 (tipo, id, cor, ingresso, duração, período, prazo, eventos)
printf '+\n\nX\n\n\n50\n100\n\n\nq\n' | $BIN exemplos/fig2_5_rm.txt --modo passo --sem-cor > "$TMP/out" 2>&1
grep -q 'tarefa X impedida de ser escalonada: com ela a utilização seria U = 1.252' "$TMP/out" \
    && ok "tarefa adicionada no passo a passo também passa pelo teste (U = 1,252, e a análise de tempo de resposta confirma)" \
    || falha "teste ao adicionar tarefa" "$(grep -i impedida "$TMP/out" | head -1)"

echo "== Servidores (parte B): um caso por servidor e um com vários"
# Os cinco arquivos estão em exemplos/, carregam e passam no teste de
# escalonabilidade sem --sem-teste. PS, DS e SS são as figuras 2.15, 2.16 e
# 2.17 com os tempos x2.
for f in servidor_bs servidor_ps servidor_ds servidor_ss servidores_varios; do
    roda_b exemplos/$f.txt > "$TMP/out"
    if ! grep -q 'Estatísticas por tarefa' "$TMP/out"; then
        falha "exemplos/$f.txt: deveria carregar e simular" "$(grep erro "$TMP/out" | head -2)"
    elif grep -q 'impedida' "$TMP/out"; then
        falha "exemplos/$f.txt: nenhuma tarefa deveria ser impedida" "$(grep impedida "$TMP/out" | head -1 | cut -c1-120)"
    else
        ok "exemplos/$f.txt: carrega e todas as tarefas passam no teste de escalonabilidade"
    fi
done
roda_b exemplos/servidor_bs.txt > "$TMP/out"
grep -q 'CPU0: \[0,4)A \[4,10)B \[10,14)A \[14,16)B \[16,18)E(BS1) \[18,20)C(BS1) \[20,24)A' "$TMP/out" \
    && grep -q '\[36,38)E(BS1) \[38,39)D(BS1)' "$TMP/out" \
    && ok "BS: só executa na CPU livre; E (com prazo) vai antes, C e D (sem prazo) em FIFO" \
    || falha "servidor BS" "$(grep 'CPU0:' "$TMP/out" | cut -c1-120)"
roda_b exemplos/servidor_ps.txt > "$TMP/out"
grep -q 'CPU0: \[0,8)A \[8,10)B \[10,12)C(PS1) \[12,20)B \[20,28)A \[28,30)B \[30,31)D(PS1)' "$TMP/out" \
    && grep -q 't=0 PS1 capacidade descartada' "$TMP/out" && grep -q 't=20 PS1 capacidade descartada' "$TMP/out" \
    && ok "PS (figura 2.15): perde a capacidade sem pendência, D espera até t = 30" \
    || falha "servidor PS" "$(grep 'CPU0:' "$TMP/out" | cut -c1-120)"
roda_b exemplos/servidor_ds.txt > "$TMP/out"
grep -q 'CPU0: \[0,8)A \[8,10)B \[10,12)C(DS1) \[12,20)B \[20,24)A \[24,25)D(DS1) \[25,29)A \[29,35)B' "$TMP/out" \
    && grep -q 'Nenhum prazo perdido' "$TMP/out" \
    && ok "DS (figura 2.16): guarda a capacidade e atende C (t = 10) e D (t = 24) na hora" \
    || falha "servidor DS" "$(grep 'CPU0:' "$TMP/out" | cut -c1-120)"
roda_b exemplos/servidor_ss.txt > "$TMP/out"
grep -q 'CPU0: \[0,2)A \[2,9)B \[9,10)C(SS1) \[10,12)A \[12,13)C(SS1) \[13,16)B \[16,18)D(SS1)' "$TMP/out" \
    && grep -q 't=29 SS1 recarga da capacidade (2 tick(s))' "$TMP/out" \
    && grep -q 't=36 SS1 recarga da capacidade (2 tick(s))' "$TMP/out" \
    && ok "SS (figura 2.17): recargas em RT = 9 + 20 = 29 e 16 + 20 = 36" \
    || falha "servidor SS" "$(grep -E 'CPU0:|SS1 recarga' "$TMP/out" | cut -c1-120)"
roda_b exemplos/servidores_varios.txt > "$TMP/out"
# Resposta do professor: sem capacidade, a tarefa continua com o servidor
# até terminar (espera a recarga dele), e não passa para outro.
grep -q 't=1 X entrou no servidor DS1' "$TMP/out" && grep -q '\[8,9)X(DS1)' "$TMP/out" \
    && ! grep -q 'X entrou no servidor SS1' "$TMP/out" \
    && ok "vários servidores: X fica com o DS1 sem capacidade e termina após a recarga (t = 8)" \
    || falha "vários servidores: X com o DS1" "$(grep 'entrou no servidor' "$TMP/out" | head -3 | tr '\n' ' ')"
grep -q '\[30,31)W(PS1)' "$TMP/out" && grep -q '\[35,36)W(PS1)' "$TMP/out" && grep -q '\[40,41)W(PS1)' "$TMP/out" \
    && ok "vários servidores: W fica com o PS1 até terminar (1 tick por período)" \
    || falha "vários servidores: W" "$(grep 'CPU0:' "$TMP/out" | cut -c1-160)"
grep -q 'class="listras"' "$TMP/g.svg" && grep -q 'class="aper"' "$TMP/g.svg" && grep -q 'class="srv-entrada"' "$TMP/g.svg" \
    && ok "SVG: servidor listrado, aperiódica com borda tracejada e entrada do servidor marcada" \
    || falha "desenho dos servidores no SVG"
# Atendimento com o professor: sinalizar a entrada de cada servidor. Além do
# losango no Gantt, as listas de eventos dizem "entrada do servidor" (e não
# "chegada", que é de tarefa comum): no modo completo e no passo a passo.
grep -q 't=0 PS1 entrada do servidor' "$TMP/out" && grep -q 't=0 BS1 entrada do servidor' "$TMP/out" \
    && printf '\nq\n' | $BIN exemplos/servidores_varios.txt --modo passo --sem-cor 2>&1 \
        | grep -q '\[t=0\] PS1 entrada do servidor' \
    && ok "entrada do servidor também nas listas de eventos (modo completo e passo a passo)" \
    || falha "entrada do servidor nas listas de eventos" "$(grep 'entrada do servidor' "$TMP/out" | head -2 | tr '\n' ' ')"
roda_b tests/validos/30_fila_do_servidor_por_prazo.txt > "$TMP/out"
grep -q 'CPU0: \[0,2)A2(PS1) \[2,4)desligada \[4,6)A1(PS1) \[6,8)desligada \[8,9)A0(PS1)' "$TMP/out" \
    && grep -q 'Nenhum prazo perdido' "$TMP/out" \
    && ok "fila do servidor: A2 (deadline 3) antes de A1 (deadline 20), e A0 (sem prazo) por último" \
    || falha "ordem da fila do servidor pelo prazo" "$(grep 'CPU0:' "$TMP/out" | cut -c1-120)"
roda_b tests/validos/31_capacidade_global_em_2_cpus.txt > "$TMP/out"
grep -q 'CPU0: \[0,1)T1 \[1,5)desligada \[5,8)A1(SS1) \[8,15)desligada \[15,16)A2(SS1)' "$TMP/out" \
    && grep -q 'CPU1: \[0,5)desligada \[5,7)A2(SS1) \[7,' "$TMP/out" \
    && grep -q 't=15 SS1 recarga da capacidade (5 tick(s))' "$TMP/out" \
    && grep -q 't=16 A2 término' "$TMP/out" \
    && ok "capacidade global: o SS1 (5) executa A1 e A2 em 2 CPUs; em 7 sobra 1 e só A1 executa; A2 espera a recarga em 15" \
    || falha "capacidade global do servidor em 2 CPUs" "$(grep -E 'CPU[01]:' "$TMP/out" | cut -c1-120)"
roda_b tests/validos/32_bs_em_2_cpus.txt > "$TMP/out"
grep -q 'CPU0: \[0,4)T1 \[4,6)A3(BS1) \[6,10)desligada' "$TMP/out" \
    && grep -q 'CPU1: \[0,3)A1(BS1) \[3,5)A2(BS1) \[5,' "$TMP/out" \
    && ok "BS com 2 CPUs: usa todas as CPUs livres, uma aperiódica em cada (A2 e A3 juntas em 4)" \
    || falha "BS em várias CPUs" "$(grep -E 'CPU[01]:' "$TMP/out" | cut -c1-120)"
roda_b tests/validos/33_bs_sem_capacidade_nem_periodo.txt > "$TMP/out"
grep -q 'CPU0: \[0,2)T1 \[2,5)A(BS1) \[5,10)desligada' "$TMP/out" \
    && grep -q "campo 'prazo' = 0; o servidor PS1 usa o período (10) como prazo" "$TMP/out" \
    && ! grep -q 'erro:' "$TMP/out" \
    && ok "BS sem capacidade nem período (duração, período e prazo 0) carrega; PS com prazo 0 usa o período" \
    || falha "BS escrito sem capacidade nem período" "$(grep -E 'erro|CPU0:' "$TMP/out" | head -2 | cut -c1-120)"
roda_b tests/validos/34_sorteio_com_o_servidor.txt > "$TMP/out"
grep -q 'CPU0: \[0,1)A1(SS1) \[1,2)A2(SS1) \[2,4)T1' "$TMP/out" \
    && grep -q 't=0 SS1 sorteio' "$TMP/out" \
    && ok "empate T1 x SS1: o sorteio é com o servidor (marca na linha dele) e ele executa A1 e depois A2" \
    || falha "sorteio com o servidor" "$(grep -E 'CPU0:|sorteio' "$TMP/out" | head -2 | cut -c1-120)"
ruim=0
for sem in 2 3 4 5 6 7 8 9 10 11 12 13; do
    $BIN tests/validos/34_sorteio_com_o_servidor.txt --modo completo --texto --sem-cor --semente $sem \
        --saida "$TMP/g.svg" > "$TMP/out" 2>&1
    grep -q -e 'CPU0: \[0,1)A1(SS1) \[1,2)A2(SS1) \[2,4)T1' -e 'CPU0: \[0,2)T1 \[2,3)A1(SS1) \[3,4)A2(SS1)' "$TMP/out" \
        || ruim=$sem
    grep -q -E 't=0 (A1|A2) sorteio' "$TMP/out" && ruim=$sem
done
[ "$ruim" = 0 ] && ok "em 12 sementes: A1 sempre antes de A2, e o sorteio nunca cai numa aperiódica" \
    || falha "ordem do servidor no sorteio (semente $ruim)"
roda_b tests/validos/27_esporadica_intervalo_minimo.txt > "$TMP/out"
grep -q 'tarefa esporádica E ignorada: as ocorrências 0 e 5 estão a 5 tick(s) uma da outra, menos que o intervalo mínimo' "$TMP/out" \
    && grep -q 'tarefa esporádica F: 3 ocorrência(s)' "$TMP/out" \
    && ok "esporádica que viola o intervalo mínimo é ignorada com aviso e o resto carrega" \
    || falha "intervalo mínimo na carga" "$(grep -E 'E ignorada|F:' "$TMP/out" | head -2)"

echo "== Inserção manual (parte B): seletor de tipo e a mesma linha de um .txt"
printf 'RM;2;1\n1;E74C3C;0;2;10;10\nPS1;2ECC71;0;2;5;5\n' > "$TMP/srv.txt"
# n -> e (esporádica): id E, cor, ingresso, C = 1, intervalo mínimo 5, prazo,
# ocorrências 0,3 (recusada) e 0,5,12; n -> a (aperiódica) A, C = 3, sem
# prazo; n -> l (digitar a linha do .txt) Z.
printf 'n\ne\nE\n\n\n1\n5\n\n0,3\n0,5,12\nn\na\nA\n\n\n3\n\n\nn\nl\nZ;FF0000;0;1;-8;;0,8,16\nq\n' \
    | $BIN "$TMP/srv.txt" --terminal --sem-cor > "$TMP/out" 2>&1
grep -q 'Linha gerada (o mesmo texto de um arquivo .txt): E;[0-9A-F]*;0;1;-5;5;0,5,12' "$TMP/out" \
    && grep -q 'Tarefa E (esporádica) adicionada' "$TMP/out" \
    && ok "esporádica pelo formulário: várias ocorrências e a linha do .txt gerada" \
    || falha "esporádica pelo formulário" "$(grep -E 'Linha gerada|erro' "$TMP/out" | head -2)"
grep -q 'as ocorrências 0 e 3 estão a 3 tick(s) uma da outra, menos que o intervalo mínimo' "$TMP/out" \
    && ok "intervalo mínimo conferido também no modo manual" || falha "intervalo mínimo no modo manual"
grep -q 'Linha gerada .*: A;[0-9A-F]*;0;3;0;;' "$TMP/out" && grep -q 'Tarefa A (aperiódica) adicionada' "$TMP/out" \
    && ok "aperiódica sem prazo: período 0 e prazo vazio na linha" || falha "aperiódica pelo formulário"
grep -q 'Tarefa Z (esporádica) adicionada' "$TMP/out" && ok "linha do .txt digitada direto, lida pelas regras do arquivo" \
    || falha "linha digitada" "$(grep -E 'erro' "$TMP/out" | tail -2)"

echo "== Figura 2.5 (tabela 2.1 com RM)"
roda exemplos/fig2_5_rm.txt > "$TMP/out"
grep -q 'CPU0: \[0,20)T1 \[20,60)T2 \[60,100)T3 \[100,120)T1 \[120,150)T3 \[150,190)T2 \[190,200)T3 \[200,220)T1' "$TMP/out" \
    && ok "A até 20, B até 60, C preemptada em 100 (A), 150 (B) e 200 (A)" \
    || falha "escalonamento da figura 2.5" "$(grep 'CPU0:' "$TMP/out" | cut -c1-150)"
[ "$(grep -c '10/10' "$TMP/out")" -eq 3 ] && ok "cada tarefa termina após 10 ativações" || falha "10 ativações"

echo "== Figura 2.6 (U = 100%)"
roda exemplos/fig2_6_rm.txt > "$TMP/out"
grep -q 't=50 T2 perda de prazo' "$TMP/out" && ok "RM: B perde o prazo em t = 50" || falha "RM: B perde o prazo em t = 50"
roda exemplos/fig2_6_edf.txt > "$TMP/out"
grep -q 't=[0-9]* T[0-9]* perda de prazo' "$TMP/out" && falha "EDF não deveria perder prazo" || ok "EDF: nenhum prazo perdido"
grep -q 'CPU0: \[0,10)T1 \[10,20)T2 \[20,30)T1 \[30,45)T2 \[45,55)T1' "$TMP/out" \
    && ok "EDF: B continua em t = 40 (deadline 50 < 60)" || falha "EDF: escalonamento da figura 2.6"

echo "== Perda de prazo de ativação acumulada (sobrecarga)"
# T2 recebe só 1 de cada 4 ticks e acumula ativações. A 4ª chega em 24 e
# vence em 32 sem nem ter começado: a perda tem que aparecer em t = 32 (o
# deadline), e não quando a ativação finalmente começa a executar.
roda tests/validos/18_ativacoes_acumuladas.txt > "$TMP/out"
grep -q 't=32 T2 perda de prazo (ativação 4)' "$TMP/out" && grep -q 't=40 T2 perda de prazo (ativação 5)' "$TMP/out" \
    && ok "perda marcada no instante exato do deadline (t = 32 e t = 40)" \
    || falha "perda de ativação acumulada" "$(grep 'perda de prazo' "$TMP/out" | tr '\n' ' ')"

echo "== Várias CPUs, CPU desligada, sorteio e quantum"
roda tests/validos/11_tres_cpus_com_sorteio.txt > "$TMP/out"
grep -q 'CPU2:' "$TMP/out" && ok "3 CPUs na linha do tempo" || falha "3 CPUs"
grep -q 'desligada' "$TMP/out" && ok "CPU desligada aparece" || falha "CPU desligada"
grep -q 'sorteio' "$TMP/out" && ok "sorteio registrado (critério 5)" || falha "sorteio"
roda exemplos/quantum_empate_total.txt > "$TMP/out"
grep -q 'CPU0: \[0,6)T. \[6,12)T.' "$TMP/out" \
    && ok "fim de quantum não tira a tarefa da CPU (critério 1)" || falha "quantum x critério 1"
roda exemplos/quantum_respeita_prazo.txt > "$TMP/out"
grep -q 'CPU0: \[0,4)T1 \[4,8)T2' "$TMP/out" && grep -q 'Nenhum prazo perdido' "$TMP/out" \
    && ok "fim de quantum não passa por cima do critério 2 (prazo)" || falha "quantum x critério 2"

echo "== Desempate: critério 2 usa o prazo relativo"
# Em t = 12 (T3 acabou), T1 (chegou em 0, prazo 20) e T2 (chegou em 10, prazo
# 10) têm o mesmo deadline absoluto (20), que é a prioridade no EDF. O
# critério 2 compara o prazo relativo (campo 'prazo', ver README "Desempate"):
# 10 < 20, então T2 vem primeiro. Pelo deadline absoluto empataria e o
# critério 3 (ingresso) daria T1.
roda tests/validos/20_desempate_prazo_absoluto.txt > "$TMP/out"
grep -q 'CPU0: \[0,12)T3 \[12,15)T2 \[15,18)T1' "$TMP/out" \
    && ok "mesmo deadline absoluto: o critério 2 (menor prazo relativo) escolhe T2" \
    || falha "critério 2 (prazo relativo)" "$(grep 'CPU0:' "$TMP/out" | head -1 | cut -c1-100)"

echo "== Desempate: critério 1 quando a próxima ativação chega no fim da anterior"
# T1 e T2 iguais (C = 5, P = 10) numa CPU. Quem executou de 5 a 10 termina a
# ativação em t = 10, no mesmo instante em que chegam as próximas das duas:
# pelo critério 1 ela continua, de 5 a 15. Só o empate de t = 0 (quando
# ninguém executava antes) vai para o sorteio.
roda tests/validos/21_criterio1_chegada_no_fim.txt > "$TMP/out"
[ "$(grep -c 'sorteio (ativação' "$TMP/out")" -eq 1 ] && grep -q 'CPU0: \[0,5)T. \[5,15)T. \[15,25)T.' "$TMP/out" \
    && ok "quem estava executando continua quando a nova ativação chega junto (sem sorteio)" \
    || falha "critério 1 com chegada no fim da ativação" "$(grep 'sorteio (ativação' "$TMP/out" | head -3 | tr '\n' ' ')"

echo "== Determinismo"
roda tests/validos/16_quarenta_tarefas.txt > "$TMP/a"
roda tests/validos/16_quarenta_tarefas.txt > "$TMP/b"
cmp -s "$TMP/a" "$TMP/b" && ok "mesma semente, mesmo resultado" || falha "determinismo"

echo "== Passo a passo: avançar/retroceder e edição"
printf 'g 60\nx %s/ida.svg\ng 150\np 50\np 40\nx %s/volta.svg\nq\n' "$TMP" "$TMP" \
    | $BIN exemplos/fig2_5_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
cmp -s "$TMP/ida.svg" "$TMP/volta.svg" && ok "voltar para t = 60 reproduz exatamente o mesmo Gantt" \
    || falha "retroceder deveria reproduzir o estado"
printf 'g 30\ne 1\n6\n0\n5\nq\n' | $BIN exemplos/fig2_6_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'não tem ativação em andamento' "$TMP/out" && ok "edição inválida recusada com motivo" \
    || falha "edição inválida deveria ser recusada"
printf 'g 25\ne 2\n7\nn 10\nt 2\nq\n' | $BIN exemplos/fig2_6_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'suspensa 10 tick' "$TMP/out" && grep -q '░' "$TMP/out" && ok "suspensão aparece no estado e no Gantt" \
    || falha "suspensão"

echo "== Suspensão por período x suspensão pelo usuário (SUSP_PERIODO / SUSP_USUARIO)"
# T1 (fig. 2.5) acaba em t = 20 e só chega de novo em t = 100: nesse intervalo
# ela está suspensa por período. Não é a suspensão do usuário, então não conta
# como tick suspenso e não pode aparecer pontilhada no Gantt.
printf 'g 30\nt 1\nf\nq\n' | $BIN exemplos/fig2_5_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'estado: suspensa: próximo período' "$TMP/out" && grep -q 'suspensa 0 tick(s)' "$TMP/out" \
    && ok "esperar o período = suspensa: próximo período, sem contar tick suspenso" \
    || falha "estado SUSP_PERIODO" "$(grep 'estado:' "$TMP/out" | head -2)"
grep -v 'Legenda' "$TMP/out" | grep -q '░' && falha "esperar o período não pode ser pontilhado no Gantt" \
    || ok "esperar o período fica vazio no Gantt (como nas figuras do capítulo)"
# A próxima ativação (t = 100) tira a tarefa da suspensão sozinha.
printf 'g 101\nt 1\nq\n' | $BIN exemplos/fig2_5_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'estado: executando' "$TMP/out" && ok "a chegada da próxima ativação encerra a suspensão por período" \
    || falha "SUSP_PERIODO deveria acabar sozinha" "$(grep 'estado:' "$TMP/out" | head -2)"
# Suspensa pelo usuário em t = 30: a chegada em t = 100 NÃO a libera; só a retomada.
printf 'g 30\ne 1\n7\ng 110\nt 1\n\ne 1\n7\nq\n' | $BIN exemplos/fig2_5_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'estado: suspensa: pelo usuário' "$TMP/out" && grep -q 'suspensa [1-9][0-9]* tick(s)' "$TMP/out" \
    && ok "suspensão do usuário sobrevive à chegada da ativação e conta ticks" \
    || falha "SUSP_USUARIO não pode ser desfeita pela chegada" "$(grep 'estado:' "$TMP/out" | head -2)"
grep -q 'Tarefa 1 retomada (pronta)' "$TMP/out" && ok "retomar com ativação pendente volta para pronta" \
    || falha "retomada de SUSP_USUARIO" "$(grep 'retomada' "$TMP/out")"

echo "== Id em texto (número ou texto; sem diferenciar maiúsculas)"
# Linhas das tarefas no Gantt do terminal, de cima para baixo (1ª faixa).
linhas_gantt() { grep '│' "$1" | grep -v '^CPU' | awk '{print $1}' | head -"$2" | tr '\n' ' '; }
# Ordem do eixo Y (menor id embaixo): texto em ordem natural, T2 antes de T10.
roda tests/validos/21_ids_texto_ordem_natural.txt > "$TMP/out"
[ "$(linhas_gantt "$TMP/out" 4)" = "T10 T2 T1 T0 " ] && ok "ordem natural: T10, T2, T1, T0 de cima para baixo" \
    || falha "ordem natural dos ids" "$(linhas_gantt "$TMP/out" 4)"
grep -E -q '\)TT|^  t=[0-9]+ TT' "$TMP/out" && falha "rótulo não pode virar TT1" \
    || ok "ids de texto sem o prefixo T na linha do tempo e nos eventos (nada de TT1)"
# Inteiros antes de texto; 0 e T0 são tarefas diferentes e com rótulos diferentes.
roda tests/validos/22_ids_misturados_0_e_T0.txt > "$TMP/out"
[ "$(linhas_gantt "$TMP/out" 6)" = "T1 T0 A 10 2 0 " ] && ok "misturados: 0 < 2 < 10 < A < T0 < T1, rótulos crus" \
    || falha "ordem dos ids misturados" "$(linhas_gantt "$TMP/out" 6)"
roda tests/validos/25_ids_negativos.txt > "$TMP/out"
[ "$(linhas_gantt "$TMP/out" 3)" = "T1 T0 T-1 " ] && ok "inteiros pelo valor: -1 embaixo, rótulos T<id>" \
    || falha "ordem dos ids negativos" "$(linhas_gantt "$TMP/out" 3)"
# '#1;...' é tarefa (tem ';'); '# comentário' sem ';' é ignorado. A&B escapado no SVG.
roda tests/validos/23_id_com_hash_espaco_e_e_comercial.txt > "$TMP/out"
grep -q '#1' "$TMP/out" && grep -q 'Tarefa 2' "$TMP/out" && ok "id '#1' vira tarefa; id com espaço no meio" \
    || falha "id '#1' / 'Tarefa 2'"
grep -q 'A&amp;B' "$TMP/g.svg" && ! grep -q 'A&B' "$TMP/g.svg" && ok "id 'A&B' escapado no SVG" || falha "escape do id no SVG"
# Latin-1 (Bloco de Notas em ANSI): aceito, e o SVG continua UTF-8 válido.
roda tests/validos/24_id_latin1.txt > "$TMP/out"
iconv -f UTF-8 -t UTF-8 "$TMP/g.svg" > /dev/null 2>&1 && ok "id em Latin-1 aceito e SVG em UTF-8 válido" \
    || falha "SVG com id em Latin-1 não é UTF-8 válido"
# Repetidos: T1/t1, 01/1 e T01/T1 são o mesmo id.
for f in 17_id_repetido_maiusculas 18_id_repetido_zero_a_esquerda 19_id_repetido_texto_numero; do
    $BIN tests/invalidos/$f.txt --validar --sem-cor 2>&1 | grep -q 'id repetido' && ok "$f: id repetido" \
        || falha "$f deveria acusar id repetido"
done
# Sugestão de id novo: maior + 1 (inteiros) ou o próximo do prefixo (T0..T10 -> T11).
printf 'n\n\n\n\n\n\n\n\nq\n' | $BIN exemplos/fig2_5_rm.txt --terminal --sem-cor > "$TMP/out" 2>&1
grep -q 'id \[4\]' "$TMP/out" && ok "sugestão com ids 1, 2, 3: 4" || falha "sugestão de id inteiro"
printf 'n\n\n\n\n\n\n\n\nq\n' | $BIN tests/validos/21_ids_texto_ordem_natural.txt --terminal --sem-cor > "$TMP/out" 2>&1
grep -q 'id \[T11\]' "$TMP/out" && ok "sugestão com T0, T1, T2, T10: T11" || falha "sugestão de id texto"
# Comandos com id em texto: t t0 acha T0; t 0 e t T0 são tarefas diferentes.
printf 't t0\n\nq\n' | $BIN tests/validos/21_ids_texto_ordem_natural.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'Tarefa T0 (TCB)' "$TMP/out" && ok "'t t0' acha a tarefa T0" || falha "busca sem diferenciar maiúsculas"
printf 't 0\n\nt T0\n\nq\n' | $BIN tests/validos/22_ids_misturados_0_e_T0.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'Tarefa 0 (TCB)' "$TMP/out" && grep -q 'Tarefa T0 (TCB)' "$TMP/out" && ok "'t 0' e 't T0' são tarefas diferentes" \
    || falha "'t 0' / 't T0'"
# Tarefa de id texto adicionada na simulação some ao voltar para antes dela.
printf 'n 5\n+\n\nX\n\n\n\n\n\n\nt X\n\np 3\nt X\nq\n' | $BIN exemplos/fig2_5_rm.txt --modo passo --sem-teste --sem-cor > "$TMP/out" 2>&1
grep -q 'Tarefa X (periódica) adicionada' "$TMP/out" && grep -q 'Tarefa X (TCB)' "$TMP/out" \
    && grep -q 'não existe tarefa com id X neste instante' "$TMP/out" \
    && ok "tarefa 'X' adicionada no passo a passo e desfeita ao voltar no tempo" || falha "adicionar tarefa de id texto"

echo "== Plugin dinâmico"
if [ -f exemplo_fifo.so ]; then
    printf 'FIFO;2;1\n1;E74C3C;0;3;10;10\n2;3498DB;1;3;10;10\n' > "$TMP/fifo.txt"
    if $BIN "$TMP/fifo.txt" --plugin exemplo_fifo.so --modo completo --texto --sem-cor \
        --saida "$TMP/g.svg" > "$TMP/out" 2>&1 && grep -q 'CPU0: \[0,3)T1 \[3,6)T2' "$TMP/out"; then
        ok "escalonador FIFO carregado de exemplo_fifo.so"
    else
        falha "plugin" "$(head -3 "$TMP/out")"
    fi
else
    echo "  (pulado: rode 'make plugins')"
fi

echo
if [ "$falhas" -eq 0 ]; then
    echo "Todos os $total testes passaram."
else
    echo "$falhas de $total testes falharam."
    exit 1
fi
