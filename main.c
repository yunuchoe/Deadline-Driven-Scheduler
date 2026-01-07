#include "FreeRTOS.h"
#include "task.h"
#include "queue.h"
#include "timers.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define T1_EXECUTION    pdMS_TO_TICKS(95)
#define T1_PERIOD       pdMS_TO_TICKS(500)

#define T2_EXECUTION    pdMS_TO_TICKS(150)
#define T2_PERIOD       pdMS_TO_TICKS(500)

#define T3_EXECUTION    pdMS_TO_TICKS(250)
#define T3_PERIOD       pdMS_TO_TICKS(750)

#define PRIORITY_USER_1 1
#define PRIORITY_USER_2 2
#define PRIORITY_USER_3 3

#define PRIORITY_GENERATOR 4
#define PRIORITY_MONITOR 5
#define PRIORITY_DDS 6


xQueueHandle createQueue;
xQueueHandle completeQueue;
xQueueHandle active_list_queue;
xQueueHandle completed_list_queue;
xQueueHandle overdue_list_queue;

xQueueHandle msg_queue;

xTimerHandle user1_timer;
xTimerHandle user2_timer;
xTimerHandle user3_timer;
xTimerHandle monitor_timer;

TaskHandle_t dd_scheduler_handle;
TaskHandle_t monitor_handle;

TaskHandle_t user_task1_handle;
TaskHandle_t user_task2_handle;
TaskHandle_t user_task3_handle;

TaskHandle_t task_generator1_handle;
TaskHandle_t task_generator2_handle;
TaskHandle_t task_generator3_handle;
TaskHandle_t monitor_task_handle;

void monitor_task(void *pvParameters );

uint32_t event_id = 0;
uint32_t id1 = 1001;
uint32_t id2 = 2001;
uint32_t id3 = 3001;


/* ===== DDS Types and Structures ===== */
typedef enum { PERIODIC, APERIODIC } task_type;

typedef struct dd_task {
    TaskHandle_t t_handle;
    task_type type;
    uint32_t task_id;
    uint32_t release_time;
    uint32_t absolute_deadline;
    uint32_t completion_time;
} dd_task;

dd_task empty_dd_task(void *pvParameters){
dd_task task;
task.t_handle = NULL;
task.type = PERIODIC;
task.task_id = 0;
task.release_time = 0;
task.absolute_deadline = 0;
task.completion_time = 0;
}

typedef struct dd_task_list {
    dd_task task;
    struct dd_task_list* next;
} dd_task_list;

///* ===== DDS Internal Lists ===== */
//dd_task_list **active_list = NULL;
//dd_task_list **completed_list = NULL;
//dd_task_list **overdue_list = NULL;

/* ===== DDS Queues and Handle ===== */
typedef enum {
    RELEASE,
    COMPLETE,
    GET_ACTIVE,
    GET_COMPLETED,
    GET_OVERDUE
} dds_msg_type;

typedef struct {
    dds_msg_type type;
    dd_task task;
    uint32_t task_id;
} dds_message;




/* ===== Linked List Functions ===== */
void add_to_list(dd_task_list **list, dd_task task) {
//printf("add to list\n");
    dd_task_list *new_node = malloc(sizeof(dd_task_list));
    new_node->task = task;
    new_node->next = NULL;

    if (*list == NULL || task.absolute_deadline < (*list)->task.absolute_deadline) {
        new_node->next = *list;
        *list = new_node;
        return;
    }

    dd_task_list *current = *list;
    while (current->next != NULL && current->next->task.absolute_deadline <= task.absolute_deadline) {
        current = current->next;
    }
    new_node->next = current->next;
    current->next = new_node;
}

void remove_from_list(dd_task_list **list, uint32_t task_id, dd_task_list **target_list, uint32_t completion_time) {
//printf("remove from list\n");
    dd_task_list *prev = NULL;
    dd_task_list *curr = *list;
    while (curr != NULL) {
        if (curr->task.task_id == task_id) {
            if (prev){
                prev->next = curr->next;
            } else {
                *list = curr->next;
            }

            curr->task.completion_time = completion_time;
            add_to_list(target_list, curr->task);
            vPortFree(curr);
            return;
        }
        prev = curr;
        curr = curr->next;
    }
}

int count_tasks(dd_task_list *list) {
//printf("count tasks\n");
    int count = 0;
    while (list) {
        count++;
        list = list->next;
    }
    //printf("Count = %d \n", count);
    return count;
}

/* ===== DDS Core Functions ===== */
void dd_scheduler_task(void *pvParameters ) {
    TickType_t current_tick;

    dd_task_list* active_list = malloc(sizeof(dd_task_list));
    dd_task_list* completed_list = malloc(sizeof(dd_task_list));
    dd_task_list* overdue_list = malloc(sizeof(dd_task_list));

//    active_list->task = NULL;
//    completed_list->task = NULL;
//    overdue_list->task = NULL;

    active_list->next = NULL;
    completed_list->next = NULL;
    overdue_list->next = NULL;

    printf("Event # \t Event \t Measured Time (ms) \t Expected Time (ms) \n");
    printf("-----------------------------------------------------------------\n");
    vTaskSuspend(NULL);

    dds_message msg;
    while (1) {
    //printf("start loop \n");

        current_tick = xTaskGetTickCount();

        if (xQueueReceive(msg_queue, &msg, portMAX_DELAY) == pdTRUE) {
        //printf("first if\n");
            switch (msg.type) {
                case RELEASE:
                    msg.task.release_time = xTaskGetTickCount();
                    add_to_list(&active_list, msg.task);

                    // Priority assignment (earliest deadline task gets higher priority)
                    dd_task_list *head = active_list;
                    if (head) {
                        vTaskPrioritySet(head->task.t_handle, configMAX_PRIORITIES - 2);
                        dd_task_list *tmp = head->next;
                        while (tmp) {
                            vTaskPrioritySet(tmp->task.t_handle, tskIDLE_PRIORITY + 1);
                            tmp = tmp->next;
                        }
                    }
                    break;
                case COMPLETE:
                printf("complete\n");
                    remove_from_list(&active_list, msg.task_id, &completed_list, xTaskGetTickCount());
                    break;
                case GET_ACTIVE:
                printf("get active\n");
                    xQueueSend(active_list_queue, &active_list, portMAX_DELAY);
                    vTaskResume(monitor_handle);
                    break;
                case GET_COMPLETED:
                printf("get completed\n");
                    xQueueSend(completed_list_queue, &completed_list, portMAX_DELAY);
                    vTaskResume(monitor_handle);
                    break;
                case GET_OVERDUE:
                printf("get overdue\n");
                    xQueueSend(overdue_list_queue, &overdue_list, portMAX_DELAY);
                    vTaskResume(monitor_handle);
                    break;
                default:
                    break;
            }
        }
    }
}


/* ===== DDS API ===== */
void create_dd_task(TaskHandle_t t_handle, task_type type, uint32_t task_id, uint32_t absolute_deadline) {
//printf("create dd task\n");
    dds_message msg;
    msg.type = RELEASE;
    msg.task.t_handle = t_handle;
    msg.task.type = type;
    msg.task.task_id = task_id;
    msg.task.absolute_deadline = absolute_deadline;

    xQueueSend(msg_queue, &msg, portMAX_DELAY);
    vTaskResume(dd_scheduler_handle);
}

void delete_dd_task(uint32_t task_id) {
//printf("delete dd task\n");
    dds_message msg;
    msg.type = COMPLETE;
    msg.task_id = task_id;

    xQueueSend(msg_queue, &msg, portMAX_DELAY);
    xQueueReceive(completeQueue, &msg, portMAX_DELAY);
    vTaskResume(dd_scheduler_handle);
}

dd_task_list* get_active_dd_task_list(void) {
    //printf("dd task list\n");
    dds_message msg = { .type = GET_ACTIVE };
    xQueueSend(msg_queue, &msg, portMAX_DELAY);
    dd_task_list* list;
    xQueueReceive(active_list_queue, &list, portMAX_DELAY);
    //int count = count_tasks(list);
    //printf("Active: %d\n", count);
    return list;
}

dd_task_list* get_completed_dd_task_list(void) {
    dds_message msg = { .type = GET_COMPLETED };
    xQueueSend(msg_queue, &msg, portMAX_DELAY);
    dd_task_list* list;
    xQueueReceive(completed_list_queue, &list, portMAX_DELAY);
    //int count = count_tasks(list);
    //printf("Completed: %d\n", count);
    return list;
}

dd_task_list* get_overdue_dd_task_list(void) {
    dds_message msg = { .type = GET_OVERDUE };
    xQueueSend(msg_queue, &msg, portMAX_DELAY);
    dd_task_list* list;
    xQueueReceive(overdue_list_queue, &list, portMAX_DELAY);
    //int count = count_tasks(list);
    //printf("overdue: %d\n", count);
    return list;
}


/* ===== Dummy User Task Example ===== */
void user_task1(void *pvParameters) {
    //printf("user task 1\n");
    uint32_t task_id = id1;
    vTaskDelay(T1_EXECUTION);  // Simulate workload
    delete_dd_task(task_id);
    while(1);
}

void user_task2(void *pvParameters) {
    //printf("user task 2\n");
    uint32_t task_id = id2;
    vTaskDelay(T2_EXECUTION);
    delete_dd_task(task_id);
    while(1);
}

void user_task3(void *pvParameters) {
    //printf("user task 3\n");
    uint32_t task_id = id3;
    vTaskDelay(T3_EXECUTION);
    delete_dd_task(task_id);
    while(1);
}

/* ===== Task Generator Example ===== */

void task_generator1(void *pvParameters) {
    //printf("task gen 1");
    static uint32_t id1 = 1001;
    while (1) {
        printf("%d \t\t Task 1 released\t %d\n", event_id++, (int)xTaskGetTickCount());
        create_dd_task(user_task1_handle, PERIODIC, id1++, (int)xTaskGetTickCount());
    }
}

void task_generator2(void *pvParameters) {
    //printf("task gen 2");
    static uint32_t id2 = 2001;
    while (1) {
        printf("%d \t\t Task 2 released\t %d\n", event_id++, (int)xTaskGetTickCount());
        create_dd_task(user_task2_handle, PERIODIC, id2++, (int)xTaskGetTickCount());
    }
}

void task_generator3(void *pvParameters) {
    //printf("task gen 3");
    static uint32_t id3 = 3001;
    while (1) {
        printf("%d \t\t Task 3 released\t %d\n", event_id++, (int)xTaskGetTickCount());
        create_dd_task(user_task3_handle, PERIODIC, id3++, (int)xTaskGetTickCount());
    }
}


/* ===== Monitor Task ===== */
void monitor_task(void *pvParameters ) {
    //printf("monitor task\n");
    while (1) {
        dd_task_list* active_list = get_active_dd_task_list();
        dd_task_list* completed_list = get_completed_dd_task_list();
        dd_task_list* overdue_list = get_overdue_dd_task_list();
        //printf("task list created\n");

        int a = count_tasks(active_list);
        //printf("count task a \n");
        int c = count_tasks(completed_list);
        //printf("count task c \n");
        int o = count_tasks(overdue_list);
        //printf("count task o \n");

        printf("Monitor Task: \t Active: %d | Completed: %d | Overdue: %d\n", a, c, o);
        vTaskSuspend(NULL);
    }

}

void task1_timer_handle(xTimerHandle xTimer) {
    //printf("task 1 timer");
    vTaskResume(task_generator1_handle);
}

void task2_timer_handle(xTimerHandle xTimer) {
    //printf("task 2 timer");
    vTaskResume(task_generator2_handle);
}

void task3_timer_handle(xTimerHandle xTimer) {
    //printf("task 3 timer");
    vTaskResume(task_generator3_handle);
}

void monitor_timer_handle(xTimerHandle xTimer) {
    //printf("monitor timer");
    vTaskResume(monitor_handle);
}


/* ===== Main ===== */
int main(void) {
// creates queues
    createQueue = xQueueCreate(10, sizeof(dds_message));
    completeQueue = xQueueCreate(10, sizeof(dds_message));
    active_list_queue = xQueueCreate(1, sizeof(dd_task_list **));
    completed_list_queue = xQueueCreate(1, sizeof(dd_task_list **));
    overdue_list_queue = xQueueCreate(1, sizeof(dd_task_list **));
    msg_queue = xQueueCreate(10, sizeof(dds_message));

    xTaskCreate(dd_scheduler_task, "DDS", configMINIMAL_STACK_SIZE, NULL, PRIORITY_DDS, &dd_scheduler_handle);

    xTaskCreate(monitor_task, "Monitor", configMINIMAL_STACK_SIZE, NULL, PRIORITY_MONITOR, &monitor_handle);
    vTaskSuspend(monitor_handle);

    monitor_timer = xTimerCreate("Monitor Timer", pdMS_TO_TICKS(500), pdTRUE, 0, monitor_timer_handle);
    xTimerStart(monitor_timer, 0);

//    // old test bench
//    xTaskCreate(user_task1, "user_task1", configMINIMAL_STACK_SIZE, NULL, PRIORITY_USER_TASKS, &user_task1_handle);
//    vTaskSuspend(user_task1_handle);
//    xTaskCreate(user_task2, "user_task2", configMINIMAL_STACK_SIZE, NULL, PRIORITY_USER_TASKS, &user_task2_handle);
//    vTaskSuspend(user_task2_handle);
//    xTaskCreate(user_task3, "user_task3", configMINIMAL_STACK_SIZE, NULL, PRIORITY_USER_TASKS, &user_task3_handle);
//    vTaskSuspend(user_task3_handle);

    // test bench
    xTaskCreate(user_task1, "user_task1", configMINIMAL_STACK_SIZE, NULL, PRIORITY_USER_1, &user_task1_handle);
    vTaskSuspend(user_task1_handle);

    xTaskCreate(user_task2, "user_task2", configMINIMAL_STACK_SIZE, NULL, PRIORITY_USER_2, &user_task2_handle);
    vTaskSuspend(user_task2_handle);

    xTaskCreate(user_task3, "user_task3", configMINIMAL_STACK_SIZE, NULL, PRIORITY_USER_3, &user_task3_handle);
    vTaskSuspend(user_task3_handle);

    // create tasks
    xTaskCreate(task_generator1, "Generator 1", configMINIMAL_STACK_SIZE, NULL, PRIORITY_GENERATOR, &task_generator1_handle);
    xTaskCreate(task_generator2, "Generator 2", configMINIMAL_STACK_SIZE, NULL, PRIORITY_GENERATOR, &task_generator2_handle);
    xTaskCreate(task_generator3, "Generator 3", configMINIMAL_STACK_SIZE, NULL, PRIORITY_GENERATOR, &task_generator3_handle);

    user1_timer = xTimerCreate("Timer 1", T1_PERIOD, pdTRUE, 0, task1_timer_handle);
    user2_timer = xTimerCreate("Timer 2", T2_PERIOD, pdTRUE, 0, task2_timer_handle);
    user3_timer = xTimerCreate("Timer 3", T3_PERIOD, pdTRUE, 0, task3_timer_handle);

    xTimerStart(user1_timer, 0);
    xTimerStart(user2_timer, 0);
    xTimerStart(user3_timer, 0);

    vTaskStartScheduler();
}

/*-----------------------------------------------------------*/
void vApplicationMallocFailedHook( void )
{
/* The malloc failed hook is enabled by setting
configUSE_MALLOC_FAILED_HOOK to 1 in FreeRTOSConfig.h.

Called if a call to pvPortMalloc() fails because there is insufficient
free memory available in the FreeRTOS heap.  pvPortMalloc() is called
internally by FreeRTOS API functions that create tasks, queues, software
timers, and semaphores.  The size of the FreeRTOS heap is set by the
configTOTAL_HEAP_SIZE configuration constant in FreeRTOSConfig.h. */
for( ;; );
}
/*-----------------------------------------------------------*/

void vApplicationStackOverflowHook( xTaskHandle pxTask, signed char *pcTaskName )
{
( void ) pcTaskName;
( void ) pxTask;

/* Run time stack overflow checking is performed if
configconfigCHECK_FOR_STACK_OVERFLOW is defined to 1 or 2.  This hook
function is called if a stack overflow is detected.  pxCurrentTCB can be
inspected in the debugger if the task name passed into this function is
corrupt. */
for( ;; );
}
/*-----------------------------------------------------------*/

void vApplicationIdleHook( void )
{
volatile size_t xFreeStackSpace;

/* The idle task hook is enabled by setting configUSE_IDLE_HOOK to 1 in
FreeRTOSConfig.h.

This function is called on each cycle of the idle task.  In this case it
does nothing useful, other than report the amount of FreeRTOS heap that
remains unallocated. */
xFreeStackSpace = xPortGetFreeHeapSize();

if( xFreeStackSpace > 100 )
{
/* By now, the kernel has allocated everything it is going to, so
if there is a lot of heap remaining unallocated then
the value of configTOTAL_HEAP_SIZE in FreeRTOSConfig.h can be
reduced accordingly. */
}
}
/*-----------------------------------------------------------*/
