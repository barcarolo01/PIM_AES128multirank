#define _POSIX_C_SOURCE 199309L
#include <wmmintrin.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "common.h"
#include <dpu.h>
#include <dpu_log.h>
#include "AdvEncStdNI.h"
#include <errno.h>

#ifndef DPU_EXE
#define DPU_EXE "./dpu"
#endif

#define NR_WORDS 44

#ifndef RANKITER
#define RANKITER 1
#endif

#if RANKITER < 40
#define NRRANKS RANKITER
#else
#define NRRANKS 40
#endif

#define AES_BLOCK_SIZE 16
#define AES_KEY_SIZE 16
#define AES_EXPANDED_KEY_SIZE 176
#define AES_ROUNDS 10
#define RC_TABLE_SIZE 10

/* Global buffers - pointers for dynamic allocation */
unsigned char *buffer_plaintext = NULL;
unsigned char *buffer_dpu_ciphertext_asynctransfer = NULL;
unsigned char *buffer_dpu_ciphertext_asyncexec = NULL;
unsigned char *buffer_ni_ciphertext = NULL;
unsigned char *buffer_t_ciphertext = NULL;

/* Single key for both implementations */
unsigned char aes_key[AES_KEY_SIZE] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};

unsigned char EK[AES_EXPANDED_KEY_SIZE];
unsigned char RC[] = {0x01, 0x02, 0x04, 0x08, 0x10, 0x20, 0x40, 0x80, 0x1B, 0x36};

static inline double get_time_seconds(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return t.tv_sec + 1.0e-9 * t.tv_nsec;  /* Correct order: sec + nsec */
}

void initialize_buffer(unsigned char *buffer, int size) {
    for (unsigned long long int i = 0; i < size; ++i) {
        buffer[i] = (unsigned char) (rand() % 256);
    }
}

void keyExpand(unsigned char* wb, const unsigned char* k)
{
	for(int i=0;i<NR_WORDS*4;++i)
	{
		if(i<16) { wb[i]=k[i]; }
		else
		{
			if(i%16 == 0)
			{
				//MSByte #3
				wb[i] = wb[i-16] ^ sbox[wb[i-3]] ^ RC[((i/16)-1)];
				++i;
				//MSByte #2 (no RC)
				wb[i] = wb[i-4*4] ^ sbox[wb[i-1*4+1]];
				++i;
				//MSByte #1 (no RC)
				wb[i] = wb[i-4*4] ^ sbox[wb[i-1*4+1]];
				++i;
				//MSByte #0 (no RC)
				wb[i] = wb[i-4*4] ^ sbox[wb[i-7]];
			}
			else{ wb[i] = wb[i-16] ^ wb[i-4]; }
		}
	}
}

/* ============================================================================
 * AES-128 SOFTWARE IMPLEMENTATION
 * ============================================================================ */
void AES128_t(unsigned char* state)
{		
		AddRoundKey(state,EK);
		for(int i=1;i<=10;++i)
		{		
			SubBytes(state,EK+16*i);
			ShiftRows(state,EK+16+i);
			if(i!=10){ MixColumns(state); }
			AddRoundKey(state,EK+16*i);
		}
}

int main(void) {
	FILE *fp = fopen("rank_scaling.csv", "r");
	int file_exists = 0;
	if (fp != NULL) {
		file_exists = 1;
		fclose(fp);
	}

	// Open in append mode
	fp = fopen("rank_scaling.csv", "a");
	if (fp == NULL) {
		return 1;
	}

	// Write header
	if (!file_exists) {
		fprintf(fp, "nRanks,dataSize,timeUPMEM_asyncTrans,timeUPMEM_asyncExec,timeNI,timeT\n");
	}
    srand(time(0));
    
    struct dpu_set_t rank_set, rank, dpu_set;
    uint32_t each_rank, each_dpu;
    int num_dpus = 0, num_ranks = 0, total_dpus = 0;
    uint32_t dpus_per_rank[256] = {0};
    unsigned long long int total_buffer_size = 0;

    double time_start_asyncTrans = 0;
    double time_start_asyncExec = 0;
    double time_end_asyncTrans = 0;
    double time_end_asyncExec = 0;
    double time_AES_NI_start = 0;
    double time_AES_NI_end = 0;
    double time_AES_t_start = 0;
    double time_AES_t_end = 0;
    
    int dpu_buffer_offset = 0;
    int dpu_ciphertext_offset = 0;
    int error_count = 0;
    
    #ifdef ASYNCTRANS
    // Allocate ranks
    DPU_ASSERT(dpu_alloc_ranks(NRRANKS, NULL, &rank_set));

    // Get total number of DPUs
    DPU_ASSERT(dpu_get_nr_dpus(rank_set, &num_dpus));
    
    // Count DPUs per rank
    DPU_RANK_FOREACH(rank_set, rank, each_rank)
    {
        int rank_dpus = 0;
        DPU_ASSERT(dpu_get_nr_dpus(rank, &rank_dpus));
        dpus_per_rank[each_rank] = rank_dpus;
        num_ranks++;
        total_dpus += rank_dpus;
    }

    DPU_ASSERT(dpu_load(rank_set, DPU_EXE, NULL));
    total_buffer_size = 64 * BUFFER_SIZE_DPU;

    // Memory allocation (HOST)
    printf("====== RUN ASYNCHRONOUS TRANSFER ======\n");
    printf("NUMBER OF RANKS ALLOCATED: %d (%d DPUs)\n",NRRANKS,total_dpus);
    printf("TOTAL DATA TO ENCRYPT: %.1f MB\n",((total_buffer_size*NRRANKS)/(1024.0*1024.0)));
    buffer_plaintext = malloc(total_buffer_size);
    buffer_dpu_ciphertext_asynctransfer = malloc(total_buffer_size);
    buffer_dpu_ciphertext_asyncexec = malloc(total_buffer_size);
    buffer_ni_ciphertext = malloc(total_buffer_size);
    buffer_t_ciphertext = malloc(total_buffer_size);


    if (!buffer_plaintext || !buffer_dpu_ciphertext_asynctransfer || !buffer_ni_ciphertext || !buffer_dpu_ciphertext_asyncexec || !buffer_t_ciphertext) {
        printf("[\033[1;31mERROR\033[0m] Memory allocation failed\n");
        printf("errno = %d (%s)\n", errno, strerror(errno));
        return 1;
    }
    
    
    // Initialize plaintext with random data
    initialize_buffer(buffer_plaintext, total_buffer_size);
    
    
    // Copy to AES-NI test buffer
    memcpy(buffer_ni_ciphertext, buffer_plaintext, total_buffer_size);
    memcpy(buffer_t_ciphertext, buffer_plaintext, total_buffer_size);
    
    /* Setup AES key for both implementations */
    aes128_load_key(aes_key); // For AES-NI
    keyExpand(EK, aes_key);   //For AES_t
    
    /* Broadcast expanded key to all DPUs */
    DPU_ASSERT(dpu_broadcast_to(rank_set, "ExpandedKey", 0, EK, 
                                 AES_EXPANDED_KEY_SIZE, DPU_XFER_DEFAULT));
	
    
    time_start_asyncTrans = get_time_seconds(); // Start measuring performance
    /* Send plaintext to all DPUs */
    DPU_RANK_FOREACH(rank_set, rank, each_rank)
    {
        dpu_buffer_offset = 0;
        DPU_FOREACH(rank, dpu_set, each_dpu)
        {
            if (dpu_buffer_offset + BUFFER_SIZE_DPU > total_buffer_size)
            {
                printf("[\033[1;31mERROR\033[0m] Buffer overflow\n");
                return 1;
            }
            DPU_ASSERT(dpu_prepare_xfer(dpu_set, buffer_plaintext + dpu_buffer_offset));
            dpu_buffer_offset += BUFFER_SIZE_DPU;
        }
        // Launch ASYNC transfer toward the rank
        DPU_ASSERT(dpu_push_xfer(rank, DPU_XFER_TO_DPU, "buffer", 0, BUFFER_SIZE_DPU, DPU_XFER_ASYNC));
    }
    
    // Wait all ranks to terminate their transfers
    //dpu_sync(rank_set);
    
    // Launch SYNC EXECUTION
    DPU_ASSERT(dpu_launch(rank_set, DPU_SYNCHRONOUS));
    
    /* Retrieve ciphertext and READ DPU LOGS */
	DPU_RANK_FOREACH(rank_set, rank, each_rank)
    {
        dpu_ciphertext_offset = 0;
		DPU_FOREACH(rank, dpu_set, each_dpu)
        {			
			DPU_ASSERT(dpu_prepare_xfer(dpu_set, buffer_dpu_ciphertext_asynctransfer + dpu_ciphertext_offset));
			dpu_ciphertext_offset += BUFFER_SIZE_DPU;
		}
		DPU_ASSERT(dpu_push_xfer(rank, DPU_XFER_FROM_DPU, "crypted", 0, BUFFER_SIZE_DPU, DPU_XFER_ASYNC));
	}
    dpu_sync(rank_set);
    time_end_asyncTrans = get_time_seconds(); // Stop measuring performance
    dpu_free(rank_set);
    #endif

    #ifdef ASYNCEXEC
    total_dpus = 0;
    num_ranks = 0;
    dpu_buffer_offset = 0;
    dpu_ciphertext_offset = 0;

    DPU_ASSERT(dpu_alloc_ranks(NRRANKS, NULL, &rank_set));
    DPU_ASSERT(dpu_get_nr_dpus(rank_set, &num_dpus));
    
    DPU_RANK_FOREACH(rank_set, rank, each_rank)
    {
        int rank_dpus = 0;
        DPU_ASSERT(dpu_get_nr_dpus(rank, &rank_dpus));
        dpus_per_rank[each_rank] = rank_dpus;
        num_ranks++;
        total_dpus += rank_dpus;
    }

    printf("====== RUN ASYNCHRONOUS EXECUTION ======\n");
    printf("NUMBER OF RANKS ALLOCATED: %d (%d DPUs)\n",NRRANKS,total_dpus);
    printf("TOTAL DATA TO ENCRYPT: %.1f MB\n",((total_buffer_size*NRRANKS)/(1024.0*1024.0)));

    DPU_ASSERT(dpu_load(rank_set, DPU_EXE, NULL));
    
    /* Broadcast expanded key to all DPUs */
    DPU_ASSERT(dpu_broadcast_to(rank_set, "ExpandedKey", 0, EK, 
                                 AES_EXPANDED_KEY_SIZE, DPU_XFER_DEFAULT));

    double time_pipelined_start = get_time_seconds();
    
    dpu_buffer_offset = 0;
    dpu_ciphertext_offset = 0;
    
    time_start_asyncExec = get_time_seconds(); // Start measuring performance
    DPU_RANK_FOREACH(rank_set, rank, each_rank)
    {
        dpu_buffer_offset = 0;
        DPU_FOREACH(rank, dpu_set, each_dpu)
        {
            if (dpu_buffer_offset + BUFFER_SIZE_DPU > total_buffer_size) {
                printf("[\033[1;31mERROR\033[0m] Buffer overflow\n");
                return 1;
            }

            DPU_ASSERT(dpu_prepare_xfer(dpu_set, buffer_plaintext + dpu_buffer_offset));
            dpu_buffer_offset += BUFFER_SIZE_DPU;
        }
        
        //DPU_ASSERT(dpu_push_xfer(rank, DPU_XFER_TO_DPU, "buffer", 0, BUFFER_SIZE_DPU, DPU_XFER_ASYNC));
        DPU_ASSERT(dpu_push_xfer(rank, DPU_XFER_TO_DPU, "buffer", 0, BUFFER_SIZE_DPU, DPU_XFER_DEFAULT));
        DPU_ASSERT(dpu_launch(rank, DPU_ASYNCHRONOUS));        
    }
    
    dpu_sync(rank_set);
    
    DPU_RANK_FOREACH(rank_set, rank, each_rank)
    {
        dpu_ciphertext_offset = 0;
        DPU_FOREACH(rank, dpu_set, each_dpu)
        {
            if (dpu_ciphertext_offset + BUFFER_SIZE_DPU > total_buffer_size) {
                printf("[\033[1;31mERROR\033[0m] Ciphertext buffer overflow\n");
                return 1;
            }
            DPU_ASSERT(dpu_prepare_xfer(dpu_set, 
                       buffer_dpu_ciphertext_asyncexec + dpu_ciphertext_offset));
            dpu_ciphertext_offset += BUFFER_SIZE_DPU;
        }
        DPU_ASSERT(dpu_push_xfer(rank, DPU_XFER_FROM_DPU, "crypted", 0, BUFFER_SIZE_DPU, DPU_XFER_ASYNC));
    }
    dpu_sync(rank_set);
    time_end_asyncExec = get_time_seconds(); // Start measuring performance
    dpu_free(rank_set);
    #endif

    // AES_NI encryption
    #ifdef AESNI
    time_AES_NI_start = get_time_seconds();
    for(int m=0;m<NRRANKS;m++)
    {
        for (unsigned long long int i = 0; i < total_buffer_size; i += AES_BLOCK_SIZE)
            aes128_enc(buffer_plaintext + i, buffer_ni_ciphertext + i);
    }
    time_AES_NI_end = get_time_seconds();
    #endif
    
    // AES_NI encryption
	#ifdef AEST
    time_AES_t_start = get_time_seconds();
    for(int m=0;m<NRRANKS;m++)
    {
        for(unsigned long long int i=0;i<total_buffer_size;i+=AES_BLOCK_SIZE)
            AES128_t(buffer_t_ciphertext+i);
    }
    time_AES_t_end = get_time_seconds();
    #endif
    
    #if defined(AESNI) && defined(AEST) && defined(ASYNCTRANS) && defined(ASYNCEXEC)
    int first_error_byte = -1;
    for (unsigned long long int i = 0; i < total_buffer_size; ++i)
    {
        if (buffer_dpu_ciphertext_asynctransfer[i] != buffer_ni_ciphertext[i] || buffer_ni_ciphertext[i] != buffer_dpu_ciphertext_asyncexec[i])
        {
            if (error_count == 0) 
                first_error_byte = i;
            
            error_count++;
            
            //if (error_count <= 10) 
                //printf("  Byte %d: DPU_1=0x%02X, DPU_2=0x%02X, AES-NI=0x%02X\n", i, buffer_dpu_ciphertext_asynctransfer[i], buffer_dpu_ciphertext_asyncexec[i], buffer_ni_ciphertext[i]);
        }
    }
    if (error_count == 0)
        printf("[\033[1;32mOK\033[0m] All data encrypted correctly\n");
    else
        printf("[\033[1;31mERROR\033[0m] %d bytes mismatch (first error at byte %d)\n", error_count, first_error_byte);
    #endif

	int MB = ((total_buffer_size*NRRANKS) / (1024 * 1024));

	fprintf(fp,"%d,%d,%.2f,%.2f,%.2f,%.2f\n",
            NRRANKS,
            MB,
            1000*(time_end_asyncTrans-time_start_asyncTrans),
            1000*(time_end_asyncExec-time_start_asyncExec),
            1000*(time_AES_NI_end-time_AES_NI_start),
            1000*(time_AES_t_end-time_AES_t_start)
    );

    // Cleaning memory
    free(buffer_plaintext);
    free(buffer_dpu_ciphertext_asynctransfer);
    free(buffer_dpu_ciphertext_asyncexec);
    free(buffer_ni_ciphertext);
    fclose(fp);
    
    printf("\n\n");
    return error_count;
}