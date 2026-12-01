#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <signal.h>
#include <pthread.h>
#include <semaphore.h>
#include <time.h>
#include <stdbool.h>
#include <errno.h>
#include <string.h>

#define AUTHOR "Jada Burton"

#define NUM_INGREDIENTS 9
#define NUM_LEAVES 3            /* indexes 0..2 are tea leaves */
#define NUM_OTHERS (NUM_INGREDIENTS - NUM_LEAVES)
#define NUM_SUPPLIERS NUM_INGREDIENTS
#define NUM_ENTHUSIASTS 18
#define INITIAL_POUCHES 4
#define MIN_RESTOCK 1
#define MAX_RESTOCK 10
#define MIN_RECIPES 15
#define MAX_RECIPES 25
#define MAX_LEAVES_PER_RECIPE 2
#define MAX_OTHERS_PER_RECIPE 4

#define RED "\033[0;31m"
#define GREEN "\033[0;92m"
#define YELLOW "\033[0;33m"
#define BLUE "\033[0;94m"
#define RESET "\033[0m"

static const char *const ingredient_name[NUM_INGREDIENTS] = {
    "white tea leaf", "green tea leaf", "oolong",
    "chamomile", "peppermint oil", "hibiscus",
    "puffed rice", "spice", "dried berries"
};

/* Shared state. Everything below is protected by table_lock. */
static pthread_mutex_t table_lock = PTHREAD_MUTEX_INITIALIZER;
static int pouches[NUM_INGREDIENTS];           /* pouches on the table */
static int waiting[NUM_INGREDIENTS];           /* enthusiasts blocked on it */
static bool restock_requested[NUM_INGREDIENTS];/* supplier already asked */
static bool shutting_down = false;
static int fixed_recipes = 0;   /* 0 = random 15..25 recipes per enthusiast */

/* supplier_wake[i]: an enthusiast posts it to wake supplier i.
 * pouch_ready[i]:   supplier i posts it once per waiting enthusiast. */
static sem_t supplier_wake[NUM_INGREDIENTS];
static sem_t pouch_ready[NUM_INGREDIENTS];

struct recipe {
    int count;
    int item[NUM_INGREDIENTS];
};

/* Return a value in [low, high] using a per-thread seed. */
static int random_between(unsigned int *seed, int low, int high)
{
    return low + (int)(rand_r(seed) % (unsigned int)(high - low + 1));
}

/* Pick 'count' distinct indexes from first..first+n-1, in random order. */
static void pick_distinct(unsigned int *seed, int first, int n, int count,
                          int *out)
{
    int pool[NUM_INGREDIENTS];
    int i;

    for (i = 0; i < n; i++)
        pool[i] = first + i;
    for (i = 0; i < count; i++) {
        int j = i + (int)(rand_r(seed) % (unsigned int)(n - i));
        int tmp = pool[i];

        pool[i] = pool[j];
        pool[j] = tmp;
        out[i] = pool[i];
    }
}

/* A recipe has 1-2 different tea leaves followed by 1-4 other ingredients. */
static void make_recipe(unsigned int *seed, struct recipe *r)
{
    int leaves = random_between(seed, 1, MAX_LEAVES_PER_RECIPE);
    int others = random_between(seed, 1, MAX_OTHERS_PER_RECIPE);

    pick_distinct(seed, 0, NUM_LEAVES, leaves, r->item);
    pick_distinct(seed, NUM_LEAVES, NUM_OTHERS, others, r->item + leaves);
    r->count = leaves + others;
}

/* Take one pouch of ingredient i, waiting for its supplier if none is left. */
static void take_ingredient(int id, int i)
{
    pthread_mutex_lock(&table_lock);
    while (pouches[i] == 0) {
        /* Inform the supplier (once) and wait until it restocks. The mutex
         * is released before blocking so the supplier can always get in. */
nano tea-enthusiasts.c        if (!restock_requested[i]) {
            restock_requested[i] = true;
            sem_post(&supplier_wake[i]);
        }
        waiting[i]++;
        pthread_mutex_unlock(&table_lock);
        sem_wait(&pouch_ready[i]);
        pthread_mutex_lock(&table_lock);
    }
    pouches[i]--;
    printf(YELLOW "Enthusiast %d took %s (%d left)" RESET "\n", id,
           ingredient_name[i], pouches[i]);
    pthread_mutex_unlock(&table_lock);
}

static void *supplier(void *arg)
{
    int i = *(const int *)arg;
    unsigned int seed = (unsigned int)time(NULL) ^ (unsigned int)(i * 7919 + 1);

    for (;;) {
        sem_wait(&supplier_wake[i]);    /* sleep until the table is empty */
        pthread_mutex_lock(&table_lock);
        if (shutting_down) {
            pthread_mutex_unlock(&table_lock);
            break;
        }
        printf(BLUE "Supplier of %s woke up to restock" RESET "\n",
               ingredient_name[i]);
        {
            int added = random_between(&seed, MIN_RESTOCK, MAX_RESTOCK);

            pouches[i] += added;
            printf(RED "Supplier added %d %s pouches to the table (now %d)"
                   RESET "\n", added, ingredient_name[i], pouches[i]);
        }
        restock_requested[i] = false;
        /* Wake every enthusiast that was waiting for this ingredient. */
        while (waiting[i] > 0) {
            waiting[i]--;
            sem_post(&pouch_ready[i]);
        }
        pthread_mutex_unlock(&table_lock);
    }
    return NULL;
}

static void *enthusiast(void *arg)
{
    int id = *(const int *)arg;
    unsigned int seed = (unsigned int)time(NULL) ^ (unsigned int)(id * 104729);
    int total = fixed_recipes > 0
                    ? fixed_recipes
                    : random_between(&seed, MIN_RECIPES, MAX_RECIPES);
    int n, k;

    for (n = 1; n <= total; n++) {
        struct recipe r;
        char line[256];
        size_t len = 0;

        make_recipe(&seed, &r);

        /* Build the message first so it is printed in one piece. */
        line[0] = '\0';
        for (k = 0; k < r.count; k++)
            len += (size_t)snprintf(line + len, sizeof(line) - len, "%s%s",
                                    k ? ", " : "", ingredient_name[r.item[k]]);
        pthread_mutex_lock(&table_lock);
        printf("Enthusiast %d recipe %d/%d: %s\n", id, n, total, line);
        pthread_mutex_unlock(&table_lock);

        for (k = 0; k < r.count; k++)
            take_ingredient(id, r.item[k]);

        pthread_mutex_lock(&table_lock);
        printf(GREEN "Enthusiast %d prepared tea %d/%d" RESET "\n", id, n,
               total);
        pthread_mutex_unlock(&table_lock);

        usleep((useconds_t)(rand() % 5000));    /* drink the tea */
    }
    return NULL;
}

static void die(const char *what, int err)
{
    fprintf(stderr, "%s: %s\n", what, strerror(err));
    exit(EXIT_FAILURE);
}

int main(int argc, char *argv[])
{
    pthread_t suppliers[NUM_SUPPLIERS];
    pthread_t enthusiasts[NUM_ENTHUSIASTS];
    int supplier_id[NUM_SUPPLIERS];
    int enthusiast_id[NUM_ENTHUSIASTS];
    int i, err;

    srand((unsigned int)time(NULL));
    if (argc > 1)
        fixed_recipes = atoi(argv[1]);

    printf("CS 370 Project 5 - Tea Enthusiast Problem - Solved by %s\n\n",
           AUTHOR);

    for (i = 0; i < NUM_INGREDIENTS; i++) {
        pouches[i] = INITIAL_POUCHES;
        if (sem_init(&supplier_wake[i], 0, 0) != 0 ||
            sem_init(&pouch_ready[i], 0, 0) != 0)
            die("sem_init", errno);
        printf("Supplier of %s initialized with %d pouches\n",
               ingredient_name[i], INITIAL_POUCHES);
    }
    printf("\n");

    for (i = 0; i < NUM_SUPPLIERS; i++) {
        supplier_id[i] = i;
        err = pthread_create(&suppliers[i], NULL, supplier, &supplier_id[i]);
        if (err != 0)
            die("pthread_create (supplier)", err);
    }
    for (i = 0; i < NUM_ENTHUSIASTS; i++) {
        enthusiast_id[i] = i + 1;
        err = pthread_create(&enthusiasts[i], NULL, enthusiast,
                             &enthusiast_id[i]);
        if (err != 0)
            die("pthread_create (enthusiast)", err);
    }

    /* Wait for the enthusiasts; the suppliers have no work left after that. */
    for (i = 0; i < NUM_ENTHUSIASTS; i++)
        pthread_join(enthusiasts[i], NULL);
    printf("All enthusiasts are done!\n");

    pthread_mutex_lock(&table_lock);
    shutting_down = true;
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
