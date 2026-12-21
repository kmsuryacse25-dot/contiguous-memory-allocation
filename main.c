/*
 * Contiguous Memory Allocation Simulator
 * Strategies: First Fit, Best Fit, Worst Fit
 * VTU OS Lab Mini-Project (C Core + trace.json Exporter)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <limits.h>
#include <ctype.h>

#define MAX_BLOCKS 25
#define MAX_PROCESSES 25
#define MAX_REASON_LEN 160

/* Represents one fixed-size memory block (partition) */
typedef struct {
    int id;             /* 1-based block number */
    int originalSize;   /* Initial size in KB */
    int remainingSize;  /* Leftover size after allocation (KB) */
    int allocatedProc;  /* 0-based process index, or -1 if free */
} Block;

/* Represents one process requesting contiguous memory */
typedef struct {
    int id;             /* 1-based process number */
    int size;           /* Required size in KB */
    int allocatedBlock; /* 0-based block index, or -1 if Not Allocated */
} Process;

/* One block check event during allocation (for trace.json animation) */
typedef struct {
    int blockIndex;
    int blockId;
    int blockSize;
    int occupied;
    int fits;
    int leftover;
    char verdict[24];   /* "rejected", "candidate", or "chosen" */
    char reason[MAX_REASON_LEN];
} CheckEvent;

/* Step-by-step allocation trace for one process */
typedef struct {
    int processIndex;
    int processId;
    int processSize;
    int checkCount;
    CheckEvent checks[MAX_BLOCKS];
    int allocated;
    int chosenBlockIndex;
    int chosenBlockId;
    int remainingInBlock;
    char explanation[MAX_REASON_LEN];
} ProcessStep;

/* Complete result for one strategy */
typedef struct {
    char key[16];       /* "first", "best", or "worst" */
    char name[32];      /* "First Fit", "Best Fit", or "Worst Fit" */
    int numBlocks;
    int numProcs;
    Block blocks[MAX_BLOCKS];
    Process procs[MAX_PROCESSES];
    ProcessStep steps[MAX_PROCESSES];
    int allocatedCount;
    int internalFrag;
    int externalFrag;
    int unusedFreeMemory;
} StrategyResult;

/* Clear remaining characters on stdin after invalid/long input */
static void flushLine(void) {
    int ch;
    while ((ch = getchar()) != '\n' && ch != EOF) {
    }
}

/* Safely read an integer within [minVal, maxVal] from stdin */
static int readInt(const char *prompt, int minVal, int maxVal) {
    char buffer[128];
    char *endPtr;
    long val;

    while (1) {
        if (prompt != NULL && prompt[0] != '\0') {
            printf("%s", prompt);
        }
        if (fgets(buffer, sizeof(buffer), stdin) == NULL) {
            return minVal;
        }
        /* Reject empty line */
        size_t len = strlen(buffer);
        if (len > 0 && buffer[len - 1] != '\n') {
            flushLine();
        }
        val = strtol(buffer, &endPtr, 10);
        while (isspace((unsigned char)*endPtr)) {
            endPtr++;
        }
        if (endPtr == buffer || *endPtr != '\0') {
            printf("  [Invalid input] Please enter a valid integer.\n");
            continue;
        }
        if (val < minVal || val > maxVal) {
            printf("  [Out of range] Enter a value between %d and %d.\n", minVal, maxVal);
            continue;
        }
        return (int)val;
    }
}

/* Initialize fresh copies of blocks and processes for a strategy */
static void initStrategyCopy(StrategyResult *res, const char *key, const char *name,
                             const int blockSizes[], int numBlocks,
                             const int procSizes[], int numProcs) {
    snprintf(res->key, sizeof(res->key), "%s", key);
    snprintf(res->name, sizeof(res->name), "%s", name);
    res->numBlocks = numBlocks;
    res->numProcs = numProcs;
    res->allocatedCount = 0;
    res->internalFrag = 0;
    res->externalFrag = 0;
    res->unusedFreeMemory = 0;

    for (int i = 0; i < numBlocks; i++) {
        res->blocks[i].id = i + 1;
        res->blocks[i].originalSize = blockSizes[i];
        res->blocks[i].remainingSize = blockSizes[i];
        res->blocks[i].allocatedProc = -1;
    }

    for (int i = 0; i < numProcs; i++) {
        res->procs[i].id = i + 1;
        res->procs[i].size = procSizes[i];
        res->procs[i].allocatedBlock = -1;
    }
}

/* Compute fragmentation and allocation totals after running a strategy */
static void finalizeMetrics(StrategyResult *res) {
    int unallocatedProcs = 0;
    res->allocatedCount = 0;
    res->internalFrag = 0;
    res->unusedFreeMemory = 0;

    for (int i = 0; i < res->numProcs; i++) {
        if (res->procs[i].allocatedBlock != -1) {
            res->allocatedCount++;
        } else {
            unallocatedProcs++;
        }
    }

    for (int b = 0; b < res->numBlocks; b++) {
        if (res->blocks[b].allocatedProc != -1) {
            /* Leftover inside an allocated block is internal fragmentation */
            res->internalFrag += res->blocks[b].remainingSize;
        } else {
            /* Completely free block contributes to unused free memory */
            res->unusedFreeMemory += res->blocks[b].originalSize;
        }
    }

    /* External fragmentation occurs when unallocated processes exist despite free holes */
    res->externalFrag = (unallocatedProcs > 0) ? res->unusedFreeMemory : 0;
}

/* Record one block check into the current process step */
static void addCheck(ProcessStep *step, int blockIdx, const Block *blk,
                     int procSize, const char *verdict, const char *reason) {
    if (step->checkCount >= MAX_BLOCKS) {
        return;
    }
    CheckEvent *ev = &step->checks[step->checkCount++];
    ev->blockIndex = blockIdx;
    ev->blockId = blk->id;
    ev->blockSize = blk->originalSize;
    ev->occupied = (blk->allocatedProc != -1);
    ev->fits = (!ev->occupied && blk->originalSize >= procSize);
    ev->leftover = ev->fits ? (blk->originalSize - procSize) : -1;
    snprintf(ev->verdict, sizeof(ev->verdict), "%s", verdict);
    snprintf(ev->reason, sizeof(ev->reason), "%s", reason);
}

/*
 * FIRST FIT:
 * Scans blocks from the beginning and assigns the first free block
 * that is large enough for the process.
 */
void firstFit(const int blockSizes[], int numBlocks,
              const int procSizes[], int numProcs,
              StrategyResult *res) {
    initStrategyCopy(res, "first", "First Fit", blockSizes, numBlocks, procSizes, numProcs);

    for (int p = 0; p < numProcs; p++) {
        ProcessStep *step = &res->steps[p];
        step->processIndex = p;
        step->processId = p + 1;
        step->processSize = procSizes[p];
        step->checkCount = 0;
        step->allocated = 0;
        step->chosenBlockIndex = -1;
        step->chosenBlockId = -1;
        step->remainingInBlock = 0;

        for (int b = 0; b < numBlocks; b++) {
            Block *blk = &res->blocks[b];
            char reason[MAX_REASON_LEN];

            if (blk->allocatedProc != -1) {
                snprintf(reason, sizeof(reason),
                         "Block %d (%d KB) is occupied by P%d",
                         blk->id, blk->originalSize, blk->allocatedProc + 1);
                addCheck(step, b, blk, procSizes[p], "rejected", reason);
                continue;
            }

            if (blk->originalSize >= procSizes[p]) {
                int leftover = blk->originalSize - procSizes[p];
                snprintf(reason, sizeof(reason),
                         "First free block that fits (%d KB >= %d KB, %d KB leftover)",
                         blk->originalSize, procSizes[p], leftover);
                addCheck(step, b, blk, procSizes[p], "chosen", reason);

                blk->allocatedProc = p;
                blk->remainingSize = leftover;
                res->procs[p].allocatedBlock = b;

                step->allocated = 1;
                step->chosenBlockIndex = b;
                step->chosenBlockId = blk->id;
                step->remainingInBlock = leftover;
                snprintf(step->explanation, sizeof(step->explanation),
                         "P%d (%d KB) -> Block %d (%d KB): first block that fits (%d KB leftover)",
                         p + 1, procSizes[p], blk->id, blk->originalSize, leftover);
                break;
            } else {
                snprintf(reason, sizeof(reason),
                         "Block %d (%d KB) is smaller than P%d (%d KB)",
                         blk->id, blk->originalSize, p + 1, procSizes[p]);
                addCheck(step, b, blk, procSizes[p], "rejected", reason);
            }
        }

        if (!step->allocated) {
            snprintf(step->explanation, sizeof(step->explanation),
                     "P%d (%d KB) -> Not Allocated: no free block >= %d KB",
                     p + 1, procSizes[p], procSizes[p]);
        }
    }

    finalizeMetrics(res);
}

/*
 * BEST FIT:
 * Checks all free blocks and picks the smallest free block
 * that is large enough (minimizes leftover space).
 */
void bestFit(const int blockSizes[], int numBlocks,
             const int procSizes[], int numProcs,
             StrategyResult *res) {
    initStrategyCopy(res, "best", "Best Fit", blockSizes, numBlocks, procSizes, numProcs);

    for (int p = 0; p < numProcs; p++) {
        ProcessStep *step = &res->steps[p];
        step->processIndex = p;
        step->processId = p + 1;
        step->processSize = procSizes[p];
        step->checkCount = 0;
        step->allocated = 0;
        step->chosenBlockIndex = -1;
        step->chosenBlockId = -1;
        step->remainingInBlock = 0;

        int bestIdx = -1;
        int bestCheckPos = -1;
        int minDiff = INT_MAX;

        for (int b = 0; b < numBlocks; b++) {
            Block *blk = &res->blocks[b];
            char reason[MAX_REASON_LEN];

            if (blk->allocatedProc != -1) {
                snprintf(reason, sizeof(reason),
                         "Block %d (%d KB) is occupied by P%d",
                         blk->id, blk->originalSize, blk->allocatedProc + 1);
                addCheck(step, b, blk, procSizes[p], "rejected", reason);
                continue;
            }

            if (blk->originalSize >= procSizes[p]) {
                int diff = blk->originalSize - procSizes[p];
                if (diff < minDiff) {
                    minDiff = diff;
                    bestIdx = b;
                    bestCheckPos = step->checkCount;
                    snprintf(reason, sizeof(reason),
                             "Fits with %d KB leftover (new smallest fit so far)", diff);
                } else {
                    snprintf(reason, sizeof(reason),
                             "Fits (%d KB leftover), larger than current best (%d KB)",
                             diff, minDiff);
                }
                addCheck(step, b, blk, procSizes[p], "candidate", reason);
            } else {
                snprintf(reason, sizeof(reason),
                         "Block %d (%d KB) is smaller than P%d (%d KB)",
                         blk->id, blk->originalSize, p + 1, procSizes[p]);
                addCheck(step, b, blk, procSizes[p], "rejected", reason);
            }
        }

        if (bestIdx != -1) {
            Block *chosen = &res->blocks[bestIdx];
            int leftover = chosen->originalSize - procSizes[p];
            chosen->allocatedProc = p;
            chosen->remainingSize = leftover;
            res->procs[p].allocatedBlock = bestIdx;

            if (bestCheckPos >= 0 && bestCheckPos < step->checkCount) {
                snprintf(step->checks[bestCheckPos].verdict,
                         sizeof(step->checks[bestCheckPos].verdict), "chosen");
                snprintf(step->checks[bestCheckPos].reason,
                         sizeof(step->checks[bestCheckPos].reason),
                         "Smallest free block that fits (%d KB leftover)", leftover);
            }

            step->allocated = 1;
            step->chosenBlockIndex = bestIdx;
            step->chosenBlockId = chosen->id;
            step->remainingInBlock = leftover;
            snprintf(step->explanation, sizeof(step->explanation),
                     "P%d (%d KB) -> Block %d (%d KB): smallest block that fits (%d KB leftover)",
                     p + 1, procSizes[p], chosen->id, chosen->originalSize, leftover);
        } else {
            snprintf(step->explanation, sizeof(step->explanation),
                     "P%d (%d KB) -> Not Allocated: no free block >= %d KB",
                     p + 1, procSizes[p], procSizes[p]);
        }
    }

    finalizeMetrics(res);
}

/*
 * WORST FIT:
 * Checks all free blocks and picks the largest free block
 * that is large enough (maximizes remaining hole size).
 */
void worstFit(const int blockSizes[], int numBlocks,
              const int procSizes[], int numProcs,
              StrategyResult *res) {
    initStrategyCopy(res, "worst", "Worst Fit", blockSizes, numBlocks, procSizes, numProcs);

    for (int p = 0; p < numProcs; p++) {
        ProcessStep *step = &res->steps[p];
        step->processIndex = p;
        step->processId = p + 1;
        step->processSize = procSizes[p];
        step->checkCount = 0;
        step->allocated = 0;
        step->chosenBlockIndex = -1;
        step->chosenBlockId = -1;
        step->remainingInBlock = 0;

        int worstIdx = -1;
        int worstCheckPos = -1;
        int maxDiff = -1;

        for (int b = 0; b < numBlocks; b++) {
            Block *blk = &res->blocks[b];
            char reason[MAX_REASON_LEN];

            if (blk->allocatedProc != -1) {
                snprintf(reason, sizeof(reason),
                         "Block %d (%d KB) is occupied by P%d",
                         blk->id, blk->originalSize, blk->allocatedProc + 1);
                addCheck(step, b, blk, procSizes[p], "rejected", reason);
                continue;
            }

            if (blk->originalSize >= procSizes[p]) {
                int diff = blk->originalSize - procSizes[p];
                if (diff > maxDiff) {
                    maxDiff = diff;
                    worstIdx = b;
                    worstCheckPos = step->checkCount;
                    snprintf(reason, sizeof(reason),
                             "Fits with %d KB leftover (new largest fit so far)", diff);
                } else {
                    snprintf(reason, sizeof(reason),
                             "Fits (%d KB leftover), smaller than current worst (%d KB)",
                             diff, maxDiff);
                }
                addCheck(step, b, blk, procSizes[p], "candidate", reason);
            } else {
                snprintf(reason, sizeof(reason),
                         "Block %d (%d KB) is smaller than P%d (%d KB)",
                         blk->id, blk->originalSize, p + 1, procSizes[p]);
                addCheck(step, b, blk, procSizes[p], "rejected", reason);
            }
        }

        if (worstIdx != -1) {
            Block *chosen = &res->blocks[worstIdx];
            int leftover = chosen->originalSize - procSizes[p];
            chosen->allocatedProc = p;
            chosen->remainingSize = leftover;
            res->procs[p].allocatedBlock = worstIdx;

            if (worstCheckPos >= 0 && worstCheckPos < step->checkCount) {
                snprintf(step->checks[worstCheckPos].verdict,
                         sizeof(step->checks[worstCheckPos].verdict), "chosen");
                snprintf(step->checks[worstCheckPos].reason,
                         sizeof(step->checks[worstCheckPos].reason),
                         "Largest free block that fits (%d KB leftover)", leftover);
            }

            step->allocated = 1;
            step->chosenBlockIndex = worstIdx;
            step->chosenBlockId = chosen->id;
            step->remainingInBlock = leftover;
            snprintf(step->explanation, sizeof(step->explanation),
                     "P%d (%d KB) -> Block %d (%d KB): largest block that fits (%d KB leftover)",
                     p + 1, procSizes[p], chosen->id, chosen->originalSize, leftover);
        } else {
            snprintf(step->explanation, sizeof(step->explanation),
                     "P%d (%d KB) -> Not Allocated: no free block >= %d KB",
                     p + 1, procSizes[p], procSizes[p]);
        }
    }

    finalizeMetrics(res);
}

/* Print detailed allocation tables for one strategy */
static void printStrategyResult(const StrategyResult *res) {
    printf("\n============================================================\n");
    printf("  STRATEGY: %s\n", res->name);
    printf("============================================================\n");

    printf("\nProcess Allocation Table:\n");
    printf("%-10s %-14s %-16s %-18s\n",
           "Process", "Size (KB)", "Allocated Block", "Block Remaining");
    printf("------------------------------------------------------------\n");
    for (int i = 0; i < res->numProcs; i++) {
        const Process *pr = &res->procs[i];
        if (pr->allocatedBlock != -1) {
            const Block *blk = &res->blocks[pr->allocatedBlock];
            printf("P%-9d %-14d Block %-10d %-18d\n",
                   pr->id, pr->size, blk->id, blk->remainingSize);
        } else {
            printf("P%-9d %-14d %-16s %-18s\n",
                   pr->id, pr->size, "Not Allocated", "-");
        }
    }

    printf("\nMemory Block Status:\n");
    printf("%-10s %-14s %-14s %-16s\n",
           "Block", "Original (KB)", "Remaining (KB)", "Status");
    printf("------------------------------------------------------------\n");
    for (int b = 0; b < res->numBlocks; b++) {
        const Block *blk = &res->blocks[b];
        if (blk->allocatedProc != -1) {
            printf("Block %-4d %-14d %-14d Allocated (P%d)\n",
                   blk->id, blk->originalSize, blk->remainingSize, blk->allocatedProc + 1);
        } else {
            printf("Block %-4d %-14d %-14d Free\n",
                   blk->id, blk->originalSize, blk->remainingSize);
        }
    }

    printf("\nSummary Metrics:\n");
    printf("  Processes Allocated    : %d / %d\n", res->allocatedCount, res->numProcs);
    printf("  Internal Fragmentation : %d KB\n", res->internalFrag);
    printf("  External Fragmentation : %d KB", res->externalFrag);
    if (res->externalFrag == 0 && res->unusedFreeMemory > 0) {
        printf(" (All processes allocated; %d KB unused free block space)",
               res->unusedFreeMemory);
    }
    printf("\n");
}

/* Print side-by-side comparison table for all three strategies */
static void printComparisonTable(const StrategyResult results[], int count) {
    printf("\n========================================================================\n");
    printf("                     STRATEGY COMPARISON TABLE\n");
    printf("========================================================================\n");
    printf("%-14s %-14s %-18s %-18s %-12s\n",
           "Strategy", "Allocated", "Internal Frag", "External Frag", "Total Frag");
    printf("------------------------------------------------------------------------\n");
    for (int i = 0; i < count; i++) {
        int totalFrag = results[i].internalFrag + results[i].externalFrag;
        printf("%-14s %2d / %-9d %-14d KB  %-14d KB  %-9d KB\n",
               results[i].name,
               results[i].allocatedCount, results[i].numProcs,
               results[i].internalFrag,
               results[i].externalFrag,
               totalFrag);
    }
    printf("========================================================================\n");
}

/* Helper to escape strings safely when writing JSON */
static void writeJsonString(FILE *fp, const char *str) {
    fputc('"', fp);
    for (const char *p = str; *p != '\0'; p++) {
        if (*p == '"' || *p == '\\') {
            fputc('\\', fp);
            fputc(*p, fp);
        } else if (*p == '\n') {
            fputs("\\n", fp);
        } else {
            fputc(*p, fp);
        }
    }
    fputc('"', fp);
}

/* Write one StrategyResult object into the open JSON file */
static void writeStrategyJson(FILE *fp, const StrategyResult *res) {
    fprintf(fp, "    \"%s\": {\n", res->key);
    fprintf(fp, "      \"name\": ");
    writeJsonString(fp, res->name);
    fprintf(fp, ",\n");

    /* Step-by-step trace */
    fprintf(fp, "      \"steps\": [\n");
    for (int s = 0; s < res->numProcs; s++) {
        const ProcessStep *st = &res->steps[s];
        fprintf(fp, "        {\n");
        fprintf(fp, "          \"processIndex\": %d,\n", st->processIndex);
        fprintf(fp, "          \"processId\": %d,\n", st->processId);
        fprintf(fp, "          \"processSize\": %d,\n", st->processSize);
        fprintf(fp, "          \"allocated\": %s,\n", st->allocated ? "true" : "false");
        fprintf(fp, "          \"chosenBlockIndex\": %d,\n", st->chosenBlockIndex);
        fprintf(fp, "          \"chosenBlockId\": %d,\n", st->chosenBlockId);
        fprintf(fp, "          \"remainingInBlock\": %d,\n", st->remainingInBlock);
        fprintf(fp, "          \"explanation\": ");
        writeJsonString(fp, st->explanation);
        fprintf(fp, ",\n");
        fprintf(fp, "          \"checks\": [\n");
        for (int c = 0; c < st->checkCount; c++) {
            const CheckEvent *ev = &st->checks[c];
            fprintf(fp, "            {\n");
            fprintf(fp, "              \"blockIndex\": %d,\n", ev->blockIndex);
            fprintf(fp, "              \"blockId\": %d,\n", ev->blockId);
            fprintf(fp, "              \"blockSize\": %d,\n", ev->blockSize);
            fprintf(fp, "              \"occupied\": %s,\n", ev->occupied ? "true" : "false");
            fprintf(fp, "              \"fits\": %s,\n", ev->fits ? "true" : "false");
            fprintf(fp, "              \"leftover\": %d,\n", ev->leftover);
            fprintf(fp, "              \"verdict\": ");
            writeJsonString(fp, ev->verdict);
            fprintf(fp, ",\n");
            fprintf(fp, "              \"reason\": ");
            writeJsonString(fp, ev->reason);
            fprintf(fp, "\n            }%s\n", (c + 1 < st->checkCount) ? "," : "");
        }
        fprintf(fp, "          ]\n");
        fprintf(fp, "        }%s\n", (s + 1 < res->numProcs) ? "," : "");
    }
    fprintf(fp, "      ],\n");

    /* Final block states */
    fprintf(fp, "      \"blockStates\": [\n");
    for (int b = 0; b < res->numBlocks; b++) {
        const Block *blk = &res->blocks[b];
        fprintf(fp,
                "        {\"blockId\": %d, \"originalSize\": %d, \"remainingSize\": %d, \"allocatedProcIndex\": %d}%s\n",
                blk->id, blk->originalSize, blk->remainingSize, blk->allocatedProc,
                (b + 1 < res->numBlocks) ? "," : "");
    }
    fprintf(fp, "      ],\n");

    /* Final process allocations */
    fprintf(fp, "      \"allocations\": [\n");
    for (int p = 0; p < res->numProcs; p++) {
        const Process *pr = &res->procs[p];
        int blkId = (pr->allocatedBlock != -1) ? res->blocks[pr->allocatedBlock].id : -1;
        fprintf(fp,
                "        {\"processId\": %d, \"size\": %d, \"allocatedBlockIndex\": %d, \"allocatedBlockId\": %d}%s\n",
                pr->id, pr->size, pr->allocatedBlock, blkId,
                (p + 1 < res->numProcs) ? "," : "");
    }
    fprintf(fp, "      ],\n");

    /* Summary metrics */
    fprintf(fp, "      \"summary\": {\n");
    fprintf(fp, "        \"allocatedCount\": %d,\n", res->allocatedCount);
    fprintf(fp, "        \"totalProcesses\": %d,\n", res->numProcs);
    fprintf(fp, "        \"internalFragmentation\": %d,\n", res->internalFrag);
    fprintf(fp, "        \"externalFragmentation\": %d,\n", res->externalFrag);
    fprintf(fp, "        \"unusedFreeMemory\": %d\n", res->unusedFreeMemory);
    fprintf(fp, "      }\n");
    fprintf(fp, "    }");
}

/* Export trace.json containing input arrays and all executed strategies */
static int writeTraceJson(const char *filename,
                          const int blockSizes[], int numBlocks,
                          const int procSizes[], int numProcs,
                          const StrategyResult results[], int count) {
    FILE *fp = fopen(filename, "w");
    if (fp == NULL) {
        fprintf(stderr, "Error: Could not open %s for writing.\n", filename);
        return 0;
    }

    fprintf(fp, "{\n");
    fprintf(fp, "  \"source\": \"C Core Simulator\",\n");

    fprintf(fp, "  \"blocks\": [");
    for (int i = 0; i < numBlocks; i++) {
        fprintf(fp, "%d%s", blockSizes[i], (i + 1 < numBlocks) ? ", " : "");
    }
    fprintf(fp, "],\n");

    fprintf(fp, "  \"processes\": [");
    for (int i = 0; i < numProcs; i++) {
        fprintf(fp, "%d%s", procSizes[i], (i + 1 < numProcs) ? ", " : "");
    }
    fprintf(fp, "],\n");

    fprintf(fp, "  \"strategies\": {\n");
    for (int i = 0; i < count; i++) {
        writeStrategyJson(fp, &results[i]);
        fprintf(fp, "%s\n", (i + 1 < count) ? "," : "");
    }
    fprintf(fp, "  }\n");
    fprintf(fp, "}\n");

    fclose(fp);
    return 1;
}

/* Load classic VTU / Silberschatz sample dataset */
static void loadSampleData(int blockSizes[], int *numBlocks,
                           int procSizes[], int *numProcs) {
    const int sampleBlocks[] = {100, 500, 200, 300, 600};
    const int sampleProcs[]  = {212, 417, 112, 426};

    *numBlocks = 5;
    for (int i = 0; i < *numBlocks; i++) {
        blockSizes[i] = sampleBlocks[i];
    }

    *numProcs = 4;
    for (int i = 0; i < *numProcs; i++) {
        procSizes[i] = sampleProcs[i];
    }
}

/* Prompt user to enter block and process sizes */
static void inputCustomData(int blockSizes[], int *numBlocks,
                            int procSizes[], int *numProcs) {
    printf("\n--- Enter Memory Blocks ---\n");
    *numBlocks = readInt("Number of memory blocks (1 - 25): ", 1, MAX_BLOCKS);
    for (int i = 0; i < *numBlocks; i++) {
        char prompt[64];
        snprintf(prompt, sizeof(prompt), "  Size of Block %d (KB, > 0): ", i + 1);
        blockSizes[i] = readInt(prompt, 1, 1000000);
    }

    printf("\n--- Enter Processes ---\n");
    *numProcs = readInt("Number of processes (1 - 25): ", 1, MAX_PROCESSES);
    for (int i = 0; i < *numProcs; i++) {
        char prompt[64];
        snprintf(prompt, sizeof(prompt), "  Size of Process P%d (KB, > 0): ", i + 1);
        procSizes[i] = readInt(prompt, 1, 1000000);
    }
}

/* Display currently loaded dataset */
static void printCurrentInput(const int blockSizes[], int numBlocks,
                              const int procSizes[], int numProcs) {
    printf("\nCurrent Blocks (%d): ", numBlocks);
    for (int i = 0; i < numBlocks; i++) {
        printf("[%d KB]%s", blockSizes[i], (i + 1 < numBlocks) ? " " : "");
    }
    printf("\nCurrent Processes (%d): ", numProcs);
    for (int i = 0; i < numProcs; i++) {
        printf("P%d(%d KB)%s", i + 1, procSizes[i], (i + 1 < numProcs) ? " " : "");
    }
    printf("\n");
}

/* Batch mode (--auto [out] or --batch <in_path> <out_path>) for server integration */
static int runBatchMode(FILE *inFp, const char *outPath) {
    int numBlocks, numProcs;
    int blockSizes[MAX_BLOCKS];
    int procSizes[MAX_PROCESSES];

    if (fscanf(inFp, "%d", &numBlocks) != 1 || numBlocks < 1 || numBlocks > MAX_BLOCKS) {
        fprintf(stderr, "Invalid number of blocks\n");
        return 1;
    }
    for (int i = 0; i < numBlocks; i++) {
        if (fscanf(inFp, "%d", &blockSizes[i]) != 1 || blockSizes[i] <= 0) {
            fprintf(stderr, "Invalid block size\n");
            return 1;
        }
    }
    if (fscanf(inFp, "%d", &numProcs) != 1 || numProcs < 1 || numProcs > MAX_PROCESSES) {
        fprintf(stderr, "Invalid number of processes\n");
        return 1;
    }
    for (int i = 0; i < numProcs; i++) {
        if (fscanf(inFp, "%d", &procSizes[i]) != 1 || procSizes[i] <= 0) {
            fprintf(stderr, "Invalid process size\n");
            return 1;
        }
    }

    StrategyResult results[3];
    firstFit(blockSizes, numBlocks, procSizes, numProcs, &results[0]);
    bestFit(blockSizes, numBlocks, procSizes, numProcs, &results[1]);
    worstFit(blockSizes, numBlocks, procSizes, numProcs, &results[2]);

    if (!writeTraceJson(outPath, blockSizes, numBlocks, procSizes, numProcs, results, 3)) {
        return 1;
    }
    return 0;
}

int main(int argc, char *argv[]) {
    /* Optional non-interactive mode used by pure-C HTTP server (Option B) */
    if (argc >= 2 && strcmp(argv[1], "--auto") == 0) {
        const char *outPath = (argc >= 3) ? argv[2] : "trace.json";
        return runBatchMode(stdin, outPath);
    }
    if (argc >= 4 && strcmp(argv[1], "--batch") == 0) {
        FILE *inFp = fopen(argv[2], "r");
        if (!inFp) {
            fprintf(stderr, "Could not open input file: %s\n", argv[2]);
            return 1;
        }
        int rc = runBatchMode(inFp, argv[3]);
        fclose(inFp);
        return rc;
    }

    int blockSizes[MAX_BLOCKS];
    int procSizes[MAX_PROCESSES];
    int numBlocks = 0;
    int numProcs = 0;

    /* Pre-load sample data so beginners can run immediately */
    loadSampleData(blockSizes, &numBlocks, procSizes, &numProcs);

    printf("============================================================\n");
    printf("   CONTIGUOUS MEMORY ALLOCATION SIMULATOR (VTU OS LAB)\n");
    printf("   Algorithms: First Fit | Best Fit | Worst Fit\n");
    printf("============================================================\n");
    printf("Sample dataset pre-loaded! You can enter custom input anytime.\n");

    int choice;
    do {
        printCurrentInput(blockSizes, numBlocks, procSizes, numProcs);
        printf("\n--- MAIN MENU ---\n");
        printf("  1. Enter Custom Memory Blocks & Processes\n");
        printf("  2. Load Sample Data (100,500,200,300,600 | 212,417,112,426)\n");
        printf("  3. Run First Fit\n");
        printf("  4. Run Best Fit\n");
        printf("  5. Run Worst Fit\n");
        printf("  6. Run All Three + Comparison Table + Export trace.json\n");
        printf("  0. Exit\n");

        choice = readInt("Select an option (0 - 6): ", 0, 6);

        StrategyResult results[3];
        switch (choice) {
            case 1:
                inputCustomData(blockSizes, &numBlocks, procSizes, &numProcs);
                break;
            case 2:
                loadSampleData(blockSizes, &numBlocks, procSizes, &numProcs);
                printf("\n  [OK] Sample data loaded.\n");
                break;
            case 3:
                firstFit(blockSizes, numBlocks, procSizes, numProcs, &results[0]);
                printStrategyResult(&results[0]);
                if (writeTraceJson("trace.json", blockSizes, numBlocks, procSizes, numProcs, results, 1)) {
                    printf("  [OK] Trace saved to trace.json\n");
                }
                break;
            case 4:
                bestFit(blockSizes, numBlocks, procSizes, numProcs, &results[0]);
                printStrategyResult(&results[0]);
                if (writeTraceJson("trace.json", blockSizes, numBlocks, procSizes, numProcs, results, 1)) {
                    printf("  [OK] Trace saved to trace.json\n");
                }
                break;
            case 5:
                worstFit(blockSizes, numBlocks, procSizes, numProcs, &results[0]);
                printStrategyResult(&results[0]);
                if (writeTraceJson("trace.json", blockSizes, numBlocks, procSizes, numProcs, results, 1)) {
                    printf("  [OK] Trace saved to trace.json\n");
                }
                break;
            case 6:
                firstFit(blockSizes, numBlocks, procSizes, numProcs, &results[0]);
                bestFit(blockSizes, numBlocks, procSizes, numProcs, &results[1]);
                worstFit(blockSizes, numBlocks, procSizes, numProcs, &results[2]);
                printStrategyResult(&results[0]);
                printStrategyResult(&results[1]);
                printStrategyResult(&results[2]);
                printComparisonTable(results, 3);
                if (writeTraceJson("trace.json", blockSizes, numBlocks, procSizes, numProcs, results, 3)) {
                    printf("\n  [OK] Full step-by-step trace exported to trace.json\n");
                }
                break;
            case 0:
                printf("\nExiting simulator. Goodbye!\n");
                break;
        }
    } while (choice != 0);

    return 0;
}
