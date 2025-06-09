/* 
 * SSI program
 * CSC 360, Summer 2025
 *
 * A simple shell interpreter (SSI) that supports the foreground 
 * and background execution of programs and the ability to change directories.
 */

/* Libraries */

#include <stdlib.h>
#include <unistd.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <wait.h>
#include <string.h>
#include <ctype.h>
#include <stdio.h>
#include <readline/readline.h>
#include <readline/history.h>
#include <signal.h>
#include <errno.h>

/* Type Definitons and Structs */

typedef typeof(void (int))  *sighandler_t;

/* Background process node */
struct bg_process{
    pid_t pid;
    char **command;
    int command_len;
    struct bg_process *next;
};

/* Background processes linked list */
struct bg_processes {
    struct bg_process *head;
    struct bg_process *tail;
    int size;
};

/* Constants */

#define MAX_LINE_LEN 1024
#define MAX_FIXED_ERR_HEADER_LEN 30
#define PROMPT_DECO_LEN 6

#define FG_PROGRAM 0
#define BG_PROGRAM 1
#define BG_ARGUMENTS 2

#define DIRECTORY 1

/* Helper Functions */

/*
* This method uses system calls to create a prompt with the format: "<username>@<hostname>: <directory> > ". 
* @param Nothing.
* @return char *: Pointer to the prompt.
*/
char *get_prompt() {
    char cwd [MAX_LINE_LEN];
    char *username;
    char hostname [MAX_LINE_LEN];
    char *prompt;
    int prompt_size;

    /* Gets current working directory absolute path. */
    if (getcwd(cwd, MAX_LINE_LEN) == NULL) {
        perror("prompt getcwd");
        exit(EXIT_FAILURE);
    }
    /* Gets username. */
    if ((username = getlogin()) == NULL) {
        perror("prompt getlogin");
        exit(EXIT_FAILURE);
    }
    /* Gets hostname. */
    if (gethostname(hostname, MAX_LINE_LEN) == -1) {
        perror("prompt gethostname");
        exit(EXIT_FAILURE);
    }

    /* Dynamically allocates a char array for prompt based on the size of the indivdual components. */
    prompt_size = strlen(username) + strlen(hostname) + strlen(cwd) + PROMPT_DECO_LEN;
    if ((prompt = (char *)malloc((prompt_size + 1) * sizeof(char))) == NULL) {
        perror("prompt malloc");
        exit(EXIT_FAILURE);
    }

    /* Combines and formats the prompt components. */
    if (snprintf(prompt, prompt_size + 1, "%s@%s: %s > ", username, hostname, cwd) == -1) {
        perror("prompt snprintf");
        exit(EXIT_FAILURE);
    }

    return prompt;
}

/*
* This method frees a dyanmically allocated array of dyanamically allocated char arrays. 
* @param array: a dyanmically allocated array of dyanamically allocated char arrays.
* @param size: size of the array.
* @return Nothing.
*/
void free_string_array(char **array, int size) {
    for (int i = 0; i <= size; i++) {
        free(array[i]);
    }
    free(array);
}

/*
* This method writes an error message with a custom header to a pipe. 
* @param header: Custom header for the error message.
* @param pfd: pipe for transmitting error message from child to parent process.
* @return Nothing.
*/
void write_error_to_pipe(char *header, int *pfd) {
    int error_msg_len = strlen(header) + strlen(": ") + strlen(strerror(errno));
    char error_msg[error_msg_len];

    /* Builds the error message */
    if (snprintf(error_msg, error_msg_len + 1, "%s: %s", header,strerror(errno)) == -1) {
        exit(EXIT_FAILURE);
    }
    /* Write the error message to the pipe. */
    write(pfd[1], error_msg, error_msg_len);
}

/*
* This method binds all standard IO to /dev/null to make a program functionally "disappear". 
* @param pfd: pipe for transmitting error message from child to parent process.
* @return Nothing.
*/
void hide_io(int * pfd) {
    int dev_null;

    /* Opens /dev/null. */
    if ((dev_null = open("/dev/null", O_CREAT|O_RDWR, S_IRUSR|S_IWUSR)) == -1) {
        write_error_to_pipe("dev/null open", pfd);
        exit(EXIT_FAILURE);
    }

    /* Binds standard IO to /dev/null. */
    if  (dup2(dev_null, STDIN_FILENO) == -1) {
        write_error_to_pipe("STDIN_FILENO dup2", pfd);
        exit(EXIT_FAILURE);
    }
    if  (dup2(dev_null, STDOUT_FILENO) == -1) {
        write_error_to_pipe("STDOUT_FILENO dup2", pfd);
        exit(EXIT_FAILURE);
    }
    if  (dup2(dev_null, STDERR_FILENO) == -1) {
        write_error_to_pipe("STDERR_FILENO dup2", pfd);
        exit(EXIT_FAILURE);
    }

    /* Close /dev/null file descriptor. */
    if (close(dev_null) == -1) {
        write_error_to_pipe("dev/null close", pfd);
        exit(EXIT_FAILURE);
    }
}

/*
* This method creates a child process and executes the program either in foreground or background.
* @param command: user's command to execute.
* @param exec_type: indicates program's execution type, 0 for forgeound and 1 for background.
* @param pfd: pipe used for error message of background process, othwise NULL.
* @return int: pid of the child process executing the command.
*/
int execute_command(char **command, int exec_type, int *pfd) {
    int pid;
    
    /* Creates a child process. */
    pid = fork();

    /* Exits if child process creation fails. */
    /* Also closes the pipe if it's a background process. */
    if (pid == -1) {
        if (exec_type == BG_PROGRAM) {
            if (close(pfd[0]) == -1) {
                perror("child pipe read close");
            }
            if (close(pfd[1]) == -1) {
                perror("child pipe write close");
            }
        }
        perror("fork");
        exit(EXIT_FAILURE);
    }
    /* If child process is created succesfully, */
    if (pid == 0) {
        /* Preperations for a background process. */
        if (exec_type == BG_PROGRAM) {
            /* Closes the read side of the pipe as it's not needed. */
            if (close(pfd[0]) == -1) {
                write_error_to_pipe("child pipe read close", pfd);
                exit(EXIT_FAILURE);
            }
            /* Makes the background program functionally disappear by binding all standard IO to /dev/null. */
            hide_io(pfd);

            /* Creates a new session for the process to detach it from forground and 
            avoid Ctrl-C termination for programs that modify their signal handling (e.g. ping). */
            if (setsid() == -1) {
                write_error_to_pipe("setsid", pfd);
                exit(EXIT_FAILURE);
            }
        /* Preperations for a foreground process. */
        } else {
            /* Enables Ctrl-C termination for the foreground process */
            if (signal(SIGINT, SIG_DFL) == SIG_ERR) {
                perror("child signal");
                exit(EXIT_FAILURE);
            }
        }
        /* Executes the command. If it's not a valid program, it exists and shows an error message. */
        if (execvp(command[exec_type], command + exec_type) == -1) {
            /* For a background process, error message is sent through pipe for immediate feedback. */
            if (exec_type == BG_PROGRAM) {
                write_error_to_pipe(command[exec_type], pfd);
            /* For a foreground process, error message can be printed as parent wait for child to finish. */
            } else {
                perror(command[exec_type]);
            }
            exit(EXIT_FAILURE);
        }
    }

    return pid;
}

/*
* This method prints the program and arguments of a background process on a line. 
* @param process: A background process.
* @return Nothing.
*/
void show_bg_process(struct bg_process *process) {
    printf("%d: %s ", process->pid, process->command[BG_PROGRAM]);
    for (int arg_i = BG_ARGUMENTS; arg_i < process->command_len; arg_i++) {
        printf("%s ", process->command[arg_i]);
    }
}

/*
* This method adds a background process to the back of a link list. 
* @param bg_list: a linked list of background proccess.
* @param bg_process: a background process to add.
* @return Nothing.
*/
void add_back_bg_process(struct bg_processes *bg_list, struct bg_process *process) {
    /* If the list is empty, makes the head and the tail point to the same process. */
    if (bg_list->head == NULL) {
        bg_list->head = process;
        bg_list->tail = process;
    /* Otherwise adds the process to the next of the tail and moves the tail to the process. */
    } else {
        bg_list->tail->next = process;
        bg_list->tail = process;
    }
    bg_list->size ++;
}

/*
* This method removes a background process from a linked list. 
* @param bg_list: a linked list of background proccess.
* @param current: a background process to remove.
* @param prev: a process that comes before the process to remove (if any).
* @return Nothing.
*/
void remove_bg_process(struct bg_processes* bg_list, struct bg_process **current, struct bg_process **prev) {
    /* Frees the proccess' command buffer. */
    free_string_array((*current)->command, (*current)->command_len);
    
    /* If the process to remove is at the head of lthe ist, move the head one element forward. */
    if (*prev == NULL) {
        bg_list->head = bg_list->head->next;
        /* Free the process buffer as it's being removed now. */
        free(*current);
        *current = bg_list->head;
        /* Additionally, if there was only one element in the list (and not it's empty), make the tail NULL as well. */
        if (*current == NULL) {
            bg_list->tail = bg_list->head;
        }
    /* Otherise, makes the previous process point to the next process directly. */
    } else {
        (*prev)->next = (*current)->next;
        /* Free the process buffer as it's being removed now. */
        free(*current);
        *current = *prev;
        /* Additionally, if the process that was removed was at the end of the list, move the tail one element backward. */
        if ((*current)->next == NULL) {
            bg_list->tail = *prev;
        }
        *current = (*current)->next;
    }
}

/*
* This method removes all background process from thr linked list. 
* @param bg_list: a linked list of background proccess.
* @return Nothing.
*/
void free_bg_list(struct bg_processes* bg_list) {
    struct bg_process * current = bg_list->head;
    struct bg_process * temp;
    while (current != NULL) {
        temp = current->next;
        free(current);
        current = temp;
    }
}

/* Main Functions */

/*
* This method reads and stores a command the user inputs.
* @param input: a line of user input.
* @param command: array used to store the tokenized user command.
* @return int: number of token read for the command including the program name and its arguments.
*/
int read_command(char *input, char ***command) {
    char *token;
    char **temp_command;
    int num_tokens = 0;

    /* Dynamically allocates an array to store a single token command at first. */
    if ((*command = (char **)malloc(sizeof(char *))) == NULL) {
        perror("command malloc");
        exit(EXIT_FAILURE);
    }

    /* Tokenizes the user input by space. */
    token = strtok(input, " ");
    while (token != NULL) {
        /* Dynamically allocates each token in the array */
        if (((*command)[num_tokens] = (char *)malloc((strlen(token) + 1) * sizeof(char))) == NULL) {
            /* Frees the array allocated so far if it fails. */
            free_string_array(*command, num_tokens);
            perror("command[num_tokens] malloc");
            exit(EXIT_FAILURE);
        }
        strncpy((*command)[num_tokens], token, strlen(token) + 1);
        num_tokens ++;
        /* Reallocates the array to store one more token or a NULL terminator. */
        /* Uses a temporary variable, so access to original array is not lost for freeing.*/
        if ((temp_command = (char **)realloc(*command, (num_tokens + 1) * sizeof(char *))) == NULL) {
            /* Frees the array allocated so far if it fails. */
            free_string_array(*command, num_tokens);
            perror("command realloc");
            exit(EXIT_FAILURE);
        }
        *command = temp_command;
        token = strtok(NULL, " ");
    }
    /* NULL terminates once all command token are read. */
    (*command)[num_tokens] = NULL;
    
    return num_tokens;
}

/*
* This method is equivalent of the cd command in bash which allows the user to change directory. 
* @param command: user command containing the new directory.
* @param prompt: prompt that needs to be updated after directory change.
* @return Nothing.
*/
void change_directory(char **command, char **prompt) {
    char *directory;
    int directory_len;
    char *username;
    int result;

    /* Gets hostname */
    if ((username = getlogin()) == NULL) {
        perror("directory getlogin");
        exit(EXIT_FAILURE);
    }

    /* If no new directory is provided, the default is "~" which is user's home directory. */
    if (command[DIRECTORY] == NULL) {   
        /* Dynamically allocates the "~" directory in user's command array since it was not provided. */
        if ((command[DIRECTORY] = (char *)malloc(sizeof(char) + 1)) == NULL) {
            perror("command[DIRECTORY] malloc");
            exit(EXIT_FAILURE);
        }
        command[DIRECTORY][0] = '~';
        command[DIRECTORY][1] = '\0';
    }

    /* If the user new directory is "~" or starts at "~", it needs to be translated to a directory path that chdir system call can read. */
    if (command[DIRECTORY][0] == '~') {
        /* Uses the user's hostname and the remainder of the new directory to dynamically allocate a directory path. */
        directory_len = strlen("/home/") + strlen(username) + strlen(command[DIRECTORY] + 1);
        if ((directory = (char *)malloc((directory_len + 1) * sizeof(char))) == NULL) {
            perror("directory malloc");
            exit(EXIT_FAILURE);
        }
        if (snprintf(directory, directory_len + 1, "/home/%s%s", username, command[DIRECTORY] + 1) == -1) {
            perror("directory snprintf");
            exit(EXIT_FAILURE);
        }
    /* Otherwise, the new directory path can be used as it is.*/
    } else {
        /* It's still dynamically allocated into a new buffer, so that a single system call of chdir can be used.*/
        directory_len = strlen(command[DIRECTORY]);
        if ((directory = (char *)malloc((directory_len + 1) * sizeof(char))) == NULL) {
            perror("directory malloc");
            exit(EXIT_FAILURE);
        }
        strncpy(directory, command[DIRECTORY], directory_len + 1);
    }

    /* Uses the system call to change the directory. */
    if (chdir(directory) == -1) {
        perror(command[DIRECTORY]);
    /* Frees the prompt buffer and updates the prompt if directory change is succesfull.*/
    } else {
        free(*prompt);
        *prompt = get_prompt();
    }

    /* Frees the directory buffer. */
    free(directory);
}

/*
* This method executes a given command in the forground. 
* @param command: user's command to execute.
* @return Nothing.
*/
void run_foreground_command(char **command) {
    int pid;
    int status;

    /* Executes foreground program in a child process. */
    pid = execute_command(command, FG_PROGRAM, NULL);

    /* Waits until child process finishes before resuming. */
    if (waitpid(pid, &status, 0) == -1) {
        perror("foreground waitpid");
        exit(EXIT_FAILURE);
    }
}

/*
* This method executes a given command in the background and adds it to the background processes list. 
* @param command: user's command to execute.
* @param command_len: number of tokens in the user's command.
* @param bg_list: a list of running background procceses.
* @return Nothing.
*/
void run_background_command(char **command, int command_len, struct bg_processes* bg_list) {
    sighandler_t signal_handler; 
    int pid;
    int num;
    struct bg_process *current;
    /* The header of the error message can't be any longer than the longest fixed header + variable program name. */
    int max_error_msg_len = MAX_FIXED_ERR_HEADER_LEN + strlen(command[BG_PROGRAM]);
    char error_msg[max_error_msg_len];
    int error_msg_len;
    int pfd[2];

    /* Creates a pipe for communicating errors of child to parent process. */
    if (pipe(pfd) < 0) {
        perror("create pipe");
        exit(EXIT_FAILURE);
    }

    /* Sets it so that the write end of the pipe closes on execution. */
    /* So it blocks parent process until child starts execution or an error occurs. */
    if (fcntl(pfd[1], F_SETFD, FD_CLOEXEC) == -1) {
        perror("fcntl");
        exit(EXIT_FAILURE);
    }

    /* Executes background program in a child process. */
    pid = execute_command(command, BG_PROGRAM, pfd);

    /* Closes the write side of the pipe as it's not needed. */
    if (close(pfd[1]) == -1) {
        perror("parent pipe write close");
        exit(EXIT_FAILURE);
    }

    /* Reads and prints the error message from the child through the pipe if there is any. */
    if ((error_msg_len = read(pfd[0], error_msg, max_error_msg_len)) == -1 ) {
        perror("parent pipe read");
        exit(EXIT_FAILURE);
    }
    if (error_msg_len > 0) {
        error_msg[error_msg_len] = '\0';
        printf("%s\n", error_msg);
    }   
    
    /* Closes the read side of the pipe as reading the pipe is done. */
    if (close(pfd[0]) == -1) {
        perror("parent pipe read close");
        exit(EXIT_FAILURE);
    }

    /* Dynamically allocates background process node. */
    if ((current = (struct bg_process *)malloc(sizeof(struct bg_process))) == NULL) {
        perror("bg process node malloc");
        exit(EXIT_FAILURE);
    }

    /* Assigns background proccess info to the node. */
    current -> pid = pid;
    current -> command = command;
    current -> command_len = command_len;
    current -> next = NULL;

    /* Adds the process background node to the back of the list. */
    add_back_bg_process(bg_list, current);
}

/*
* This method finds, removes, and cleans buffers for termianted background processes..
* @param bg_list: a list of running background procceses.
* @return Nothing.
*/
void check_bg_processes(struct bg_processes* bg_list) {
    int status;
    int pid;
    struct bg_process *prev = NULL;
    struct bg_process *current = bg_list->head;

    /* Goes through the background processes list. */
    while (current != NULL) {
        /* Checks if the child background process has ended without hanging.*/
        /* If it there's an error it exists. */
        if ((pid = waitpid(current->pid, &status, WNOHANG)) == -1) {
            perror("background waitpid");
            exit(EXIT_FAILURE);
        /* If it has terminated succesfully then shows termination messages and removes it from the list.*/
        } else if (pid > 0) {
            show_bg_process(current);
            printf("has terminated.\n");
            bg_list->size --;
            remove_bg_process(bg_list, &current, &prev);
        /* Otherise, goes to the next background process. */
        } else {
            prev = current;
            current = current -> next;
        } 
    }
}

/*
* This method prints background processes currently in the background processes list.
* @param bg_list: a list of running background procceses.
* @return Nothing.
*/
void get_bg_processes(struct bg_processes *bg_list) {
    struct bg_process *current = bg_list->head;
    while (current != NULL) {
        show_bg_process(current);
        printf("\n");
        current = current -> next;
    }
    printf("Total Background jobs:  %d\n", bg_list->size);
}

int main(int argc, char *argv[]) {
    char *prompt;
    char *input;
    char **command;
    int command_len;
    struct bg_processes bg_list = {NULL, NULL, 0};
    int user_terminated = 0; 

    /* Esnures that Ctrl-C is ignored and doesn't terminate the shell interpreter. */
    if (signal(SIGINT, SIG_IGN) == SIG_ERR) {
        perror("parent signal");
        exit(EXIT_FAILURE);
    }

    /* Prompt */
    prompt = get_prompt();
  
    do {
        input = readline(prompt);
        /* Makes sure the next prompt is on a new line after 
        Ctrl-D which returns EOF and causes readline to fail. */
        if (input == NULL) {
            printf("\n");
        }
        /* Only proceeses the input if it's non-empty and not NULL. */
        if (input != NULL) {
            /* Tokenizes the input by space */
            command_len = read_command(input, &command);
            /* Attempts to execute a built-in or external program if command is non-empty. */
            if (command_len > 0) {
                /* Exists the shell interpreter and frees command buffer. */
                if (!strncmp(command[0], "exit", strlen(command[0]))) {
                    user_terminated = 1;
                    free_string_array(command, command_len);
                    free_bg_list(&bg_list);
                } else {
                    /* Before any action, finds, removes, and cleans buffers for termianted background processes. */
                    check_bg_processes(&bg_list);
                    /* Changes directory and frees command buffer. */
                    if (!strncmp(command[0], "cd", strlen(command[0]))) {
                    change_directory(command, &prompt);
                    free_string_array(command, command_len);
                    /* Executes an external program in background. */
                    } else if (!strncmp(command[0], "bg", strlen(command[0]))) {
                        run_background_command(command, command_len, &bg_list);
                    /* Lists running background processes and frees command buffer. */
                    } else if (!strncmp(command[0], "bglist", strlen(command[0]))) {
                        get_bg_processes(&bg_list);
                        free_string_array(command, command_len);
                    /* Executes an external program in foreground and frees command buffer. */
                    } else {
                        run_foreground_command(command);
                        free_string_array(command, command_len);
                    }
                }
            } else {
                /* Handles checking background process when user just presses enter (empty input) */
                check_bg_processes(&bg_list);
            }
            /* Frees input buffer */
            free(input);
        }
    /* Continues running the shell interpreter until user enters "exit". */
    } while (!user_terminated);

    /* Frres the prompt buffer. */
    free(prompt);
}