#include "wsh.h"
#include "dynamic_array.h"
#include "utils.h"
#include "hash_map.h"

#include <stdio.h>
#include <errno.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <unistd.h>   // for access, fork, execv
#include <sys/types.h> 
#include <sys/wait.h>   // for waitpid
 #include <limits.h>  

int rc;
HashMap *alias_hm = NULL;
// Global dynamic array for command history
DynamicArray *history_da = NULL; 

int wsh_exit(int argc, char **argv);
int wsh_alias(int argc, char **argv);
int wsh_unalias(int argc, char **argv);
int wsh_which(int argc, char **argv);
int wsh_path(int argc, char **argv);
int wsh_cd(int argc, char **argv);
int wsh_history(int argc, char **argv);
int execute_pipeline(char **segments, int num_segments);

struct
{
  const char *name;
  int (*func)(int, char **);
} builtins[] = {
    {"exit", wsh_exit},
    {"alias", wsh_alias},
    {"unalias", wsh_unalias},
    {"which", wsh_which},
    {"path", wsh_path},
    {"cd", wsh_cd},
    {"history", wsh_history},
    {NULL, NULL}
    };

/**
 * @Brief Terminates the shell.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_FAILURE (1) if called with arguments, otherwise calls clean_exit
 */
int wsh_exit(int argc, char **argv)
{
  assert(strcmp(*argv,"exit")==0);
  // It is an error to provide any arguments to exit
  if (argc > 1)
  {
    wsh_warn(INVALID_EXIT_USE); // Incorrect usage of exit. Too many arguments\n
    return EXIT_FAILURE;
  }

  // Terminates the shell
  clean_exit(rc); // rc holds the exit code of the last command
  return EXIT_SUCCESS; // Should not be reached
}

/**
 * @Brief Displays a list of previously executed commands.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_SUCCESS (0) on success, EXIT_FAILURE (1) on error
 */


int wsh_history(int argc, char **argv) // added
{
  // Error handling: More than one argument
  if (argc > 2)
  {
    wsh_warn(INVALID_HISTORY_USE); // Incorrect usage of history. Correct format: history | history n\n
    return EXIT_FAILURE;
  }

  if (argc == 1)
  {
    da_print(history_da);
    //fflush(stdout);
    // // Print all commands, one per line
    // for (size_t i = 0; i < history_da->size; i++)
    // {
    //   // The history stores commands as entered, including the newline from fgets().
    //   fprintf(stdout, "%s", history_da->data[i]);
    //   fflush(stdout);
    // }
    return EXIT_SUCCESS;
  }
  else // argc == 2: history n
  {
    const char *arg = argv[1];
    long n;
    char *endptr;

    // Try to parse argument to an integer
    // We use strtol for robust parsing and error checking
    n = strtol(arg, &endptr, 10);

    // Check 1: If the whole string was not converted (not a number) or is non-positive
    if (endptr == arg || *endptr != '\0' || n <= 0)
    {
      wsh_warn(HISTORY_INVALID_ARG); // Invalid argument passed to history\n
      return EXIT_FAILURE;
    }

    // Check 2: If n is out of range (less than 1 or greater than the number of commands in history)
    if ((size_t)n > history_da->size)
    {
      wsh_warn(HISTORY_INVALID_ARG); // Invalid argument passed to history\n
      return EXIT_FAILURE;
    }

    // Print the nth command (1-based index, so array index is n - 1)
    fprintf(stdout, "%s", history_da->data[n - 1]);
    fflush(stdout);
    return EXIT_SUCCESS;
  }
}

/**
 * @Brief Manages command aliases.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_SUCCESS (0) on success, EXIT_FAILURE (1) on error
 */
int wsh_alias(int argc, char **argv)
{
  // alias by itself should print all currently defined aliases
  if (argc == 1)
  {
    hm_print_sorted(alias_hm); // Print sorted ascending
    fflush(stdout);
    return EXIT_SUCCESS;
  }

  // Check format: alias name = command
  if (argc > 4 || strcmp(argv[2], "=") != 0)
  {
    // Incorrect format check. Examples of incorrect usage:
    // alias ll 'ls -l' (missing '=')
    // alias ll = ls -l (missing single quotes around command with spaces)
    // alias = 'ls -l' (missing name)
    // The parsing function already handles missing closing quote, but not the general format
    wsh_warn(INVALID_ALIAS_USE); // Reusing alias error for general alias format error
    return EXIT_FAILURE;
  }

  const char *name = argv[1];
  const char *command = " ";
  if(argc == 4){
    command = argv[3];
  }

  // The name cannot be empty
  if (strlen(name) == 0)
  {
    wsh_warn(INVALID_ALIAS_USE); // Incorrect usage of alias. Correct format: unalias name\n
    return EXIT_FAILURE;
  }
  
  // Acceptable because the command can be empty: alias ll = and alias ll = ''
  // hm_put handles both creation and overwriting
  hm_put(alias_hm, name, command);

  return EXIT_SUCCESS;
}

/**
 * @Brief Removes an existing alias.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_SUCCESS (0) on success, EXIT_FAILURE (1) on error
 */
int wsh_unalias(int argc, char **argv)
{
  // Correct format: unalias name
  if (argc != 2)
  {
    wsh_warn(INVALID_UNALIAS_USE); // Incorrect usage of unalias. Correct format: unalias name\n
    return EXIT_FAILURE;
  }

  const char *name = argv[1];

  // If name is not defined as an alias, this command has no effect (not an error)
  hm_delete(alias_hm, name);

  return EXIT_SUCCESS;
}

/**
 * @Brief Searches for an executable command.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_SUCCESS (0) on success, EXIT_FAILURE (1) on error
 */
int wsh_which(int argc, char **argv)
{
  // Correct format: which name
  if (argc != 2)
  {
    wsh_warn(INVALID_WHICH_USE); // Incorrect usage of which. Correct format: which name\n
    return EXIT_FAILURE;
  }

  const char *name = argv[1];

  // 1. Check if name is an alias
  char *alias_cmd = hm_get(alias_hm, name);
  if (alias_cmd)
  {
    fprintf(stdout, WHICH_ALIAS, name, alias_cmd);
    fflush(stdout);
    return EXIT_SUCCESS;
  }

  // 2. Check if name is a builtin command
  // Note: Only check for the primary builtins listed in the prompt
  // const char *builtins[] = {"exit", "alias", "unalias", "which", "path", "cd", NULL};
  for (int i = 0; builtins[i].name != NULL; i++)
  {
    if (strcmp(name, builtins[i].name) == 0)
    {
      fprintf(stdout, WHICH_BUILTIN, name);
      fflush(stdout);
      return EXIT_SUCCESS;
    }
  }

  // 3. Search for an executable file
  char *full_path = NULL;
  
  // If it starts with '.' or '/', treat as path and do not search PATH
  if (name[0] == '.' || name[0] == '/')
  {
    // Check if the file exists and is executable
    if (access(name, X_OK) == 0)
    {
      full_path = strdup(name);
      if (!full_path) { perror("strdup"); clean_exit(EXIT_FAILURE); }
    }
  }
  else
  {
    // Search in PATH
    char *path_env = getenv("PATH");

    if (path_env == NULL || strlen(path_env) == 0)
    {
      // PATH empty or not set\n error for external command execution
      // For which, we just proceed to "not found" if no path is available to search.
      // The shell should print `PATH empty or not set\n` only when executing an external command and PATH is empty
    }
    else
    {
      char *path_copy = strdup(path_env);
      if (!path_copy) { perror("strdup"); clean_exit(EXIT_FAILURE); }
      
      char *dir = strtok(path_copy, ":"); // PATH is a colon-separated list
      while (dir != NULL)
      {
        // Construct the full path: dir/name
        size_t path_len = strlen(dir) + strlen(name) + 2; // +1 for '/' and +1 for '\0'
        char *temp_path = malloc(path_len);
        if (!temp_path) { perror("malloc"); free(path_copy); clean_exit(EXIT_FAILURE); }
        
        sprintf(temp_path, "%s/%s", dir, name);

        // Check if file exists and is executable
        if (access(temp_path, X_OK) == 0)
        {
          full_path = temp_path; // Found it
          break;
        }

        free(temp_path);
        dir = strtok(NULL, ":");
      }
      free(path_copy);
    }
  }

  if (full_path)
  {
    // Print: name: found at {path}
    fprintf(stdout, WHICH_EXTERNAL, name, full_path);
    free(full_path);
    return EXIT_SUCCESS;
  }
  else
  {
    // Print: name: not found\n
    fprintf(stdout,WHICH_NOT_FOUND, name);
    return EXIT_FAILURE;
  }
}

/**
 * @Brief Views and modifies the PATH environment variable.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_SUCCESS (0) on success, EXIT_FAILURE (1) on error
 */
int wsh_path(int argc, char **argv)
{
  // Correct format: path | path dir1:dir2:...:dirN
  if (argc > 2)
  {
    wsh_warn(INVALID_PATH_USE); // Incorrect usage of path. Correct format: path dir1:dir2:...:dirN\n
    return EXIT_FAILURE;
  }

  if (argc == 1)
  {
    // Print the current value of PATH
    char *path_env = getenv("PATH");
    if (path_env)
    {
      fprintf(stdout, "%s\n", path_env);
      fflush(stdout);
    }
    // If PATH is not set, print nothing (or empty string, depending on requirements)
    // The instruction implies the initial PATH is /bin, so it should exist.
    return EXIT_SUCCESS;
  }
  else // argc == 2
  {
    // Set PATH to the specified string
    if (setenv("PATH", argv[1], 1) == -1) // Overwrite if exists (1)
    {
      perror("setenv"); // System call failure
      return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
  }
}

/**
 * @Brief Changes the current working directory.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return EXIT_SUCCESS (0) on success, EXIT_FAILURE (1) on error
 */
int wsh_cd(int argc, char **argv)
{
  // Correct format: cd | cd directory
  if (argc > 2)
  {
    wsh_warn(INVALID_CD_USE); // Incorrect usage of cd. Correct format: cd | cd directory\n
    return EXIT_FAILURE;
  }

  char *dir_to_go = NULL;

  if (argc == 1)
  {
    // Change to HOME directory
    dir_to_go = getenv("HOME");
    if (!dir_to_go)
    {
      wsh_warn(CD_NO_HOME); // cd: HOME not set\n
      return EXIT_FAILURE;
    }
  }
  else // argc == 2
  {
    dir_to_go = argv[1];
  }

  // Change the current working directory
  if (chdir(dir_to_go) == -1)
  {
    // If the specified directory does not exist or is not a directory
    perror("cd"); // Print: cd: No such file or directory\n
    return EXIT_FAILURE;
  }

  return EXIT_SUCCESS;
}

// Array of builtin commands for easy lookup


/***************************************************
 * Helper Functions
 ***************************************************/
/**
 * @Brief Free any allocated global resources
 */
void wsh_free(void)
{
  // Free any allocated resources here

  // Free alias hashmap memory
  if (alias_hm != NULL) { 
    hm_free(alias_hm); alias_hm = NULL;
     }
  // Free the history dynamic array memory
  if (history_da != NULL) { 
    da_free(history_da); history_da = NULL; 
    }
}

/**
 * @Brief Cleanly exit the shell after freeing resources
 *
 * @param return_code The exit code to return
 */
void clean_exit(int return_code)
{
  wsh_free();
  exit(return_code);
}

/**
 * @Brief Print a warning message to stderr and set the return code
 *
 * @param msg The warning message format string
 * @param ... Additional arguments for the format string
 */
void wsh_warn(const char *msg, ...)
{
  va_list args;
  va_start(args, msg);

  vfprintf(stderr, msg, args);
  va_end(args);
  rc = EXIT_FAILURE;
}

/**
 * @Brief Main entry point for the shell
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings
 * @return
 */
int main(int argc, char **argv)
{
  alias_hm = hm_create();
  history_da = da_create(0); // added (assuming da_create(0) uses default capacity)

  setenv("PATH", "/bin", 1); // setting the ENV path variable 
  if (argc > 2)
  {
    wsh_warn(INVALID_WSH_USE);
    return EXIT_FAILURE;
  }
  switch (argc)
  {
    case 1:
      interactive_main();
      break;
    case 2:
      rc = batch_main(argv[1]);
      break;
    default:
      break;
  }
  wsh_free();
  return rc;
}

void free_argv(char **argv, int argc)
{
  for (int i = 0; i < argc; i++)
  {
    free(argv[i]);
    argv[i] = NULL;
  }
}

/**
 * @Brief Executes an external command by forking and using execv.
 * Handles PATH searching and error reporting.
 *
 * @param argc Number of arguments
 * @param argv Array of argument strings (argv[0] is the command name)
 * @return EXIT_SUCCESS (0) on child process execution success, EXIT_FAILURE (1) on error
 */
int execute_external_command(int argc, char **argv)
{ 
  assert(argc>0);
  char *command_name = argv[0];
  char *full_path = NULL;
  int is_absolute_or_relative = 0;

  // Check if it's an absolute ('/') or relative ('.') path
  if (command_name[0] == '/' || (command_name[0] == '.' && command_name[1] == '/'))
  {
    is_absolute_or_relative = 1;
    // Do not search PATH
    full_path = strdup(command_name);
    if (!full_path) { perror("strdup"); clean_exit(EXIT_FAILURE); }
  }
  else
  {
    // Search in PATH
    char *path_env = getenv("PATH");

    if (path_env == NULL || strlen(path_env) == 0)
    {
      // PATH empty or not set\n error
      wsh_warn(EMPTY_PATH);
      return EXIT_FAILURE;
    }

    char *path_copy = strdup(path_env);
    if (!path_copy) { perror("strdup"); clean_exit(EXIT_FAILURE); }
    
    char *dir = strtok(path_copy, ":");
    while (dir != NULL)
    {
      size_t path_len = strlen(dir) + strlen(command_name) + 2;
      char *temp_path = malloc(path_len);
      if (!temp_path) { perror("malloc"); free(path_copy); clean_exit(EXIT_FAILURE); }
      
      sprintf(temp_path, "%s/%s", dir, command_name);

      // Check if file exists and is executable (X_OK)
      if (access(temp_path, X_OK) == 0)
      {
        full_path = temp_path; // Found it
        break;
      }

      free(temp_path);
      dir = strtok(NULL, ":");
    }
    free(path_copy);
  }

  // If path was not found or the path given was not executable
  if (!full_path || (is_absolute_or_relative && access(full_path, X_OK) != 0))
  {
    if (full_path) free(full_path);
    // Command not found or not executable: %s\n
    wsh_warn(CMD_NOT_FOUND, command_name);
    return EXIT_FAILURE;
  }

  // Fork a process for each new command
  pid_t pid = fork();
  if (pid < 0)
  {
    perror("fork");
    free(full_path);
    return EXIT_FAILURE;
  }
  else if (pid == 0) // Child process
  {
    // Execute the command
    // full_path is the program, argv is the arguments (including program name)
    execv(full_path, argv); 
    
    // If execv returns, there was an error
    // The specific error from execv can be from ENOENT (not found) or EACCES (no permission).
    // We already checked access, so this indicates a final failure (e.g., exec format error)
    // We must clean up memory and exit the child process
    wsh_warn(CMD_NOT_FOUND, command_name);
    free(full_path);
    // We use a non-zero exit code for error in child process
    _exit(EXIT_FAILURE); 
  }
  else // Parent process
  {
    int status;
    // Wait for the child process to finish
    if (waitpid(pid, &status, 0) == -1)
    {
      perror("waitpid");
      free(full_path);
      return EXIT_FAILURE;
    }

    free(full_path);
    // Return code is the exit value of the last command
    if (WIFEXITED(status))
    {
      rc = WEXITSTATUS(status);
    }
    else
    {
      rc = EXIT_FAILURE;
    }
    return EXIT_SUCCESS; // Parent process is successful in running the command
  }
}


/**
 * @Brief Executes a single command line.
 * Handles alias substitution, built-in commands, and external commands.
 *
 * @param cmdline The full command line string (potentially with a newline)
 * @return EXIT_SUCCESS(0) on success, EXIT_FAILURE(1) on error
 */
int execute_command(const char *cmdline)
{

  // The history should store the commands as they were entered.
  if (cmdline != NULL && strlen(cmdline) > 0) // added: check for non-empty input
  {                                           // added
    // Check for just a newline/spaces (empty command)
    char *temp = strdup(cmdline);
    if (temp) {
        // Simple trim check to avoid logging lines with only whitespace/newline
        size_t len = strlen(temp);
        if (len > 0 && temp[len-1] == '\n') temp[len-1] = '\0';
        if (strspn(temp, " \t") != strlen(temp)) { // If it contains non-whitespace characters
            da_put(history_da, cmdline);        // added: Log the raw command string
        }
        free(temp);
    }
  }  

  char *argv[MAX_ARGS + 1]; // +1 for NULL termination
  int argc = 0;

  // Step 1: Parse the command line
  parseline_no_subst(cmdline, argv, &argc);

  if (argc == 0)
  {
    return EXIT_SUCCESS;
  }

  char *command = argv[0];
  char *temp_cmdline = NULL; // Stores the modified command line string if an alias is used
  int result = EXIT_SUCCESS;
  
  // Step 2: Handle Alias Substitution (Only on the first token)
  char *alias_cmd = hm_get(alias_hm, command);

  if (alias_cmd)
  {
    // Alias found. We need to construct a new command line: (alias_cmd) + (remaining args)
    // The alias should only be replaced if it appears as the first token.
    
    // Calculate required size for the new command line string
    size_t new_cmdline_len = strlen(alias_cmd);
    
    // Add space for each remaining argument and the argument itself
    for (int i = 1; i < argc; i++)
    {
        // Add 1 for the space separator before the argument
        new_cmdline_len += 1 + strlen(argv[i]); 
    }
    new_cmdline_len += 1; // +1 for the null terminator

    temp_cmdline = malloc(new_cmdline_len);
    if (!temp_cmdline) { perror("malloc"); clean_exit(EXIT_FAILURE); }
    
    // Start with the alias command
    strcpy(temp_cmdline, alias_cmd);

    // Append the remaining original arguments, separated by a space
    for (int i = 1; i < argc; i++)
    {
      strcat(temp_cmdline, " ");
      strcat(temp_cmdline, argv[i]);
    }
    
    // Free old arguments from the initial parsing
    free_argv(argv, argc); 
    
    // Re-parse the substituted command line
    parseline_no_subst(temp_cmdline, argv, &argc);

    if (argc == 0)
    {
      free(temp_cmdline);
      return EXIT_SUCCESS;
    }
    command = argv[0]; // Update command after substitution
  }
  
  // Step 3: Check for Built-in Commands
  int is_builtin = 0;
  for (int i = 0; builtins[i].name != NULL; i++)
  {
    if (strcmp(command, builtins[i].name) == 0)
    {
      is_builtin = 1;
      // Built-ins do not fork a new process
      rc = builtins[i].func(argc, argv);
      result = rc == EXIT_SUCCESS ? EXIT_SUCCESS : EXIT_FAILURE;
      break;
    }
  }

  // Step 4: Execute External Command
  if (!is_builtin)
  {
    result = execute_external_command(argc, argv);
  }

  // Step 5: Clean up allocated memory for arguments
  free_argv(argv, argc);
  if (temp_cmdline) free(temp_cmdline);

  return result;
}


/***************************************************
 * Modes of Execution
 ***************************************************/

/**
 * @Brief Interactive mode: print prompt and wait for user input
 * execute the given input and repeat
 */
void interactive_main(void)
{
  // TODO: Implement interactive mode here
  char cmdline[MAX_LINE]; // Max line size is 1024
  while (1)
  {
    fprintf(stdout, PROMPT); // Display a prompt 'wsh> '
    fflush(stdout);            // Ensure prompt is displayed immediately

    if (!fgets(cmdline, sizeof(cmdline), stdin)) {
      if (ferror(stdin)) {
        fprintf(stderr, "fgets error\n");
        clearerr(stdin);
      }
      // On EOF, clean exit with last rc
      clean_exit(rc);
    }

    // Execute the command, ignoring the returned status for continuation logic
    execute_command(cmdline);
    // Shell should not crash or exit on error; it should continue
  }
  // Exit cleanly upon loop termination (EOF)
  clean_exit(rc); 
}

/**
 * @Brief Batch mode: read commands from script file line by line
 * execute each command and repeat until EOF
 *
 * @param script_file Path to the script file
 * @return EXIT_SUCCESS(0) on success, EXIT_FAILURE(1) on error
 */

int batch_main(const char *script_file)
{
  // TODO: Implement batch mode here
 // printf("%s\n",script_file);
  FILE *fp = fopen(script_file, "r");
  if (fp == NULL)
  {
    // If the file passed to batch mode does not exist
    perror("fopen"); // fopen: No such file or directory\n
    rc = EXIT_FAILURE;
    return EXIT_FAILURE;
  }

  char cmdline[MAX_LINE];
  int result = EXIT_SUCCESS;

  // Read commands from the file without printing a prompt
  while (fgets(cmdline, MAX_LINE, fp) != NULL)
  {
    // Execute the command
    result = execute_command(cmdline);
    // Continue to next command regardless of error
  }

  fclose(fp);
  return result;
}

/***************************************************
 * Parsing
 ***************************************************/

/**
 * @Brief Parse a command line into arguments without doing
 * any alias substitutions.
 * Handles single quotes to allow spaces within arguments.
 *
 * @param cmdline The command line to parse
 * @param argv Array to store the parsed arguments (must be preallocated)
 * @param argc Pointer to store the number of parsed arguments
 */
void parseline_no_subst(const char *cmdline, char **argv, int *argc)
{
  if (!cmdline)
  {
    *argc = 0;
    argv[0] = NULL;
    return;
  }
  char *buf = strdup(cmdline);
  if (!buf)
  {
    perror("strdup");
    clean_exit(EXIT_FAILURE);
  }
  /* Replace trailing newline with space */
  const size_t len = strlen(buf);
  if (len > 0 && buf[len - 1] == '\n')
    buf[len - 1] = ' ';
  else
  {
    char *new_buf = realloc(buf, len + 2);
    if (!new_buf)
    {
      perror("realloc");
      free(buf);
      clean_exit(EXIT_FAILURE);
    }
    buf = new_buf;
    strcat(buf, " ");
  }

  int count = 0;
  char *p = buf;
  while (*p && *p == ' ')
    p++; /* skip leading spaces */

  while (*p)
  {
    char *token_start = p;
    char *token = NULL;
    if (*p == '\'')
    {
      token_start = ++p;
      token = strchr(p, '\'');
      if (!token)
      {
        /* Handle missing closing quote - Print `Missing closing quote` to stderr */
        wsh_warn(MISSING_CLOSING_QUOTE);
        free(buf);
        for (int i = 0; i < count; i++) free(argv[i]);
        *argc = 0;
        argv[0] = NULL;
        return;
      }
      *token = '\0';
      p = token + 1;
    }
    else
    {
      token = strchr(p, ' ');
      if (!token)
        break;
      *token = '\0';
      p = token + 1;
    }
    argv[count] = strdup(token_start);
    if (!argv[count]) {
      perror("strdup");
      for (int i = 0; i < count; i++) free(argv[i]);
      free(buf);
      clean_exit(EXIT_FAILURE);
    }
    count++;
    while (*p && (*p == ' '))
      p++;
  }
  argv[count] = NULL;
  *argc = count;
  free(buf);
}

