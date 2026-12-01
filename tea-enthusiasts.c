#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#include <stdbool.h>
#include <errno.h>

#define AUTHOR "Jada Burton"

#define NUM_INGREDIENTS 9
#define NUM_LEAVES 3          /* ingredients 0, 1, 2 are tea leaves */
#define NUM_SUPPLIERS 9
#define NUM_ENTHUSIASTS 18
#define INITIAL_POUCHES 4

#define RED "\033[0;31m"
#define GREEN "\033[0;92m"
#define YELLOW "\033[0;33m"
#define BLUE "\033[0;94m"
#define RESET "\033[0m"

const char *ingredient_name[NUM_INGREDIENTS] = {
    "white tea leaf", "green tea leaf", "oolong",
    "chamomile", "peppermint oil", "hibiscus",
    "puffed rice", "spice", "dried berries"
};

/* ---------- Global shared data (protected by table_lock) ---------- */
pthread_mutex_t table_lock = PTHREAD_MUTEX_INITIALIZER;
int pouches[NUM_INGREDIENTS];             /* pouches on the table */
int waiting[NUM_INGREDIENTS];             /* enthusiasts waiting for an ingredient */
bool restock_requested[NUM_INGREDIENTS];  /* true if supplier was already woken */
bool done = false;                        /* set when all enthusiasts finish */
int fixed_recipes = 0;                    /* 0 = random 15..25 recipes */

/* supplier_wake[i]: enthusiasts post this to wake supplier i
 * pouch_ready[i]:   supplier i posts this once for each waiting enthusiast */
sem_t supplier_wake[NUM_INGREDIENTS];
sem_t pouch_ready[NUM_INGREDIENTS];

/* Returns a random number from low to high (inclusive) */
int random_between(unsigned int *seed, int low, int high)
{
    return low + rand_r(seed) % (high - low + 1);
}

/* Enthusiast takes one pouch of ingredient i. If there are none, it wakes
 * the supplier and waits until the supplier adds more. */
void take_ingredient(int id, int i)
{
    pthread_mutex_lock(&table_lock);

    while (pouches[i] == 0) {
        /* Wake the supplier only once, even if many enthusiasts wait */
        if (restock_requested[i] == false) {
            restock_requested[i] = true;
            sem_post(&supplier_wake[i]);
        }
        waiting[i]++;
        pthread_mutex_unlock(&table_lock);   /* unlock BEFORE sleeping */
        sem_wait(&pouch_ready[i]);           /* wait for the supplier */
        pthread_mutex_lock(&table_lock);
    }

    pouches[i]--;
    printf(YELLOW "Enthusiast %d took %s (%d left)" RESET "\n",
           id, ingredient_name[i], pouches[i]);
    pthread_mutex_unlock(&table_lock);
}

void *supplier(void *arg)
{
    int i = *(int *)arg;
    unsigned int seed = time(NULL) + i * 100;
    int added;

    while (1) {
        sem_wait(&supplier_wake[i]);   /* sleep until an enthusiast needs me */

        pthread_mutex_lock(&table_lock);
        if (done == true) {
            pthread_mutex_unlock(&table_lock);
            break;
        }

        printf(BLUE "Supplier of %s woke up to restock" RESET "\n",
               ingredient_name[i]);

        added = random_between(&seed, 1, 10);
        pouches[i] = pouches[i] + added;
        printf(RED "Supplier added %d %s pouches to the table (now %d)" RESET "\n",
               added, ingredient_name[i], pouches[i]);

        restock_requested[i] = false;

        /* Tell every waiting enthusiast that pouches are available */
        while (waiting[i] > 0) {
            waiting[i]--;
            sem_post(&pouch_ready[i]);
        }
        pthread_mutex_unlock(&table_lock);
    }
    return NULL;
}

void *enthusiast(void *arg)
{
    int id = *(int *)arg;
    unsigned int seed = time(NULL) + id * 1000;
    int total, n, k;
    int num_leaves, num_others;
    int recipe[6];        /* at most 2 leaves + 4 others */
    int count, item, j;
    bool repeat;

    if (fixed_recipes > 0)
        total = fixed_recipes;
    else
        total = random_between(&seed, 15, 25);

    for (n = 1; n <= total; n++) {

        /* ----- Build a random recipe ----- */
        num_leaves = random_between(&seed, 1, 2);
        num_others = random_between(&seed, 1, 4);
        count = 0;

        /* pick different tea leaves (ingredients 0..2) */
        while (count < num_leaves) {
            item = random_between(&seed, 0, NUM_LEAVES - 1);
            repeat = false;
            for (j = 0; j < count; j++) {
                if (recipe[j] == item)
                    repeat = true;
            }
            if (repeat == false) {
                recipe[count] = item;
                count++;
            }
        }

        /* pick different other ingredients (ingredients 3..8) */
        while (count < num_leaves + num_others) {
            item = random_between(&seed, NUM_LEAVES, NUM_INGREDIENTS - 1);
            repeat = false;
            for (j = num_leaves; j < count; j++) {
                if (recipe[j] == item)
                    repeat = true;
            }
            if (repeat == false) {
                recipe[count] = item;
                count++;
            }
        }

        /* ----- Print the recipe on one line (lock keeps it together) ----- */
        pthread_mutex_lock(&table_lock);
        printf("Enthusiast %d recipe %d/%d: ", id, n, total);
        for (k = 0; k < count; k++) {
            printf("%s", ingredient_name[recipe[k]]);
            if (k < count - 1)
                printf(", ");
        }
        printf("\n");
        pthread_mutex_unlock(&table_lock);

        /* ----- Get each ingredient ----- */
        for (k = 0; k < count; k++)
            take_ingredient(id, recipe[k]);

        pthread_mutex_lock(&table_lock);
        printf(GREEN "Enthusiast %d prepared tea %d/%d" RESET "\n", id, n, total);
        pthread_mutex_unlock(&table_lock);

        usleep(rand_r(&seed) % 5000);   /* drink the tea */
    }
    return NULL;
}

int main(int argc, char *argv[])
{
    pthread_t suppliers[NUM_SUPPLIERS];
    pthread_t enthusiasts[NUM_ENTHUSIASTS];
    int supplier_id[NUM_SUPPLIERS];
    int enthusiast_id[NUM_ENTHUSIASTS];
    int i;

    /* optional: ./tea-enthusiasts 1  runs just 1 recipe per enthusiast */
    if (argc > 1)
        fixed_recipes = atoi(argv[1]);

    printf("CS 370 Project 5 - Tea Enthusiast Problem - Solved by %s\n", AUTHOR);

    for (i = 0; i < NUM_INGREDIENTS; i++) {
        pouches[i] = INITIAL_POUCHES;
        waiting[i] = 0;
        restock_requested[i] = false;
        sem_init(&supplier_wake[i], 0, 0);
        sem_init(&pouch_ready[i], 0, 0);
        printf("Supplier of %s initialized with %d pouches\n",
               ingredient_name[i], INITIAL_POUCHES);
    }

    for (i = 0; i < NUM_SUPPLIERS; i++) {
        supplier_id[i] = i;
        pthread_create(&suppliers[i], NULL, supplier, &supplier_id[i]);
    }

    for (i = 0; i < NUM_ENTHUSIASTS; i++) {
        enthusiast_id[i] = i + 1;
        pthread_create(&enthusiasts[i], NULL, enthusiast, &enthusiast_id[i]);
    }

    /* Wait for all enthusiasts to finish */
    for (i = 0; i < NUM_ENTHUSIASTS; i++)
        pthread_join(enthusiasts[i], NULL);

    printf("All enthusiasts are done!\n");

    /* Wake the suppliers one last time so they can exit */
    pthread_mutex_lock(&table_lock);
    done = true;
    pthread_mutex_unlock(&table_lock);

    for (i = 0; i < NUM_SUPPLIERS; i++)
        sem_post(&supplier_wake[i]);
    for (i = 0; i < NUM_SUPPLIERS; i++)
        pthread_join(suppliers[i], NULL);

    for (i = 0; i < NUM_INGREDIENTS; i++) {
        sem_destroy(&supplier_wake[i]);
        sem_destroy(&pouch_ready[i]);
    }
    pthread_mutex_destroy(&table_lock);

    return 0;
}
