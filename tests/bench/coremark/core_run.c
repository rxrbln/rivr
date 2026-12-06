/*
core_main.c's iterate and its setup of a run (static memory, all three
algorithms, TOTAL_DATA_SIZE 2000) for EEMBC's CoreMark sources in this
directory, as coremark_run(seed1, seed2, seed3, iterations, out): out gets
crclist, crcmatrix, crcstate, crc. After core_main.c, Copyright 2018
Embedded Microprocessor Benchmark Consortium, original author Shay Gal-on.

Licensed under the Apache License, Version 2.0 (the "License"); you may not
use this file except in compliance with the License. You may obtain a copy
of the License at http://www.apache.org/licenses/LICENSE-2.0
Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS, WITHOUT
WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied. See the
License for the specific language governing permissions and limitations
under the License.
Port: Copyright (C) 2026 René Rebe <rene@exactco.de>
SPDX-License-Identifier: Apache-2.0
*/
#include "coremark.h"

volatile ee_s32 seed1_volatile, seed2_volatile, seed3_volatile, seed4_volatile, seed5_volatile;
ee_u32 default_num_contexts = 1;

static void
iterate_run(core_results *res)
{
    ee_u32 i;
    ee_u16 crc;
    res->crc       = 0;
    res->crclist   = 0;
    res->crcmatrix = 0;
    res->crcstate  = 0;
    for (i = 0; i < res->iterations; i++)
    {
        crc      = core_bench_list(res, 1);
        res->crc = crcu16(crc, res->crc);
        crc      = core_bench_list(res, -1);
        res->crc = crcu16(crc, res->crc);
        if (i == 0)
            res->crclist = res->crc;
    }
}

/* pointer aligned: the list at its start holds pointers (SPARC V9 traps on
   misaligned ones; gcc word-aligns only char arrays, as EEMBC's ee_u8 block) */
static _Alignas(void *) ee_u32 static_memblk[2000 / 4];

void
coremark_run(ee_s16 seed1, ee_s16 seed2, ee_s16 seed3, ee_u32 iterations, ee_u16 *out)
{
    core_results res;
    ee_u32 j;
    res.seed1       = seed1;
    res.seed2       = seed2;
    res.seed3       = seed3;
    res.iterations  = iterations;
    res.execs       = ALL_ALGORITHMS_MASK;
    res.memblock[0] = (void *)static_memblk;
    res.size        = 2000 / NUM_ALGORITHMS;
    for (j = 0; j < NUM_ALGORITHMS; j++)
        res.memblock[j + 1] = (char *)(res.memblock[0]) + res.size * j;
    res.list = core_list_init(res.size, res.memblock[1], res.seed1);
    core_init_matrix(res.size, res.memblock[2], (ee_s32)res.seed1 | (((ee_s32)res.seed2) << 16), &res.mat);
    core_init_state(res.size, res.seed1, res.memblock[3]);
    iterate_run(&res);
    out[0] = res.crclist;
    out[1] = res.crcmatrix;
    out[2] = res.crcstate;
    out[3] = res.crc;
}
