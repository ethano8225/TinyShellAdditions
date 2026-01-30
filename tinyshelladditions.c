// code that worked with some provided code to allow a "tiny shell" to work properly.


/* do_pipeline - if a command contains a pipe/multiple pipes, execute as intended.
 * The job list is not changed, and SIGCHLD is blocked so sigchld_handler doesnt mess things up
 * (added for assignment 5)
 */
static void do_pipeline(char **argv)
{
    int i, j;

    // Find the start index of each command in the pipeline
    int cmd_start[MAXARGS];
    int n_cmds = 0;

    cmd_start[0] = 0;
    n_cmds = 1;

    for (i = 0; argv[i] != NULL; i++) {
        if (!strcmp(argv[i], "|")) {
            argv[i] = NULL;              // terminate previous argv segment
            cmd_start[n_cmds++] = i + 1;
        }
    }

    if (n_cmds <= 1) { // only 1 (or none) arg given, no command to execute
        return;
    }

    int n_pipes = n_cmds - 1;

    int pipefd[n_pipes][2]; // One pipe to connect each command

    for (i = 0; i < n_pipes; i++) {
        if (pipe(pipefd[i]) < 0)
            unix_error("pipe error");
    }

    // prevent issues with sigchld handler by blocking it 
    sigset_t mask, prev;
    sigemptyset(&mask);
    sigaddset(&mask, SIGCHLD);
    if (sigprocmask(SIG_BLOCK, &mask, &prev) < 0)
        unix_error("sigprocmask error");

    pid_t pids[n_cmds];

    for (i = 0; i < n_cmds; i++) { // make a fork for each stage of the pipeline,
        pid_t pid = fork();          // allows for handling of multiple pipes 
        if (pid < 0) {
            unix_error("fork error");
        }
        else if (pid == 0) {         // i'th child

            // Set child's signal mask to its original state
            if (sigprocmask(SIG_SETMASK, &prev, NULL) < 0)
                unix_error("sigprocmask child error");

            // if its not the first command checked, use dup2 to put the file descriptor in the correct location.
            // Pretty similar to the given dup2 command
            if (i > 0) {
                if (dup2(pipefd[i-1][0], STDIN_FILENO) < 0)
                    unix_error("dup2 stdin error");
            }
            
            // if its not the last command given, use dup2 to put the file descriptor in the correct location
            if (i < n_cmds - 1) {
                if (dup2(pipefd[i][1], STDOUT_FILENO) < 0)
                    unix_error("dup2 stdout error");
            }

            // Once done, close the pipe fds in this child (also taken from the example given)
            for (j = 0; j < n_pipes; j++) {
                close(pipefd[j][0]);
                close(pipefd[j][1]);
            }
            
            char **cmd_argv = &argv[cmd_start[i]];
            if (cmd_argv[0] == NULL)
                exit(0);
            
            // attempt to execute the desired command
            if (execve(cmd_argv[0], cmd_argv, environ) < 0) {
                printf("%s: Command not found\n", cmd_argv[0]);
                exit(0);
            }
        }
        else {
            // if pid ! <0 or 0, it is the parent
            pids[i] = pid;
        }
    }

    // Out of the main for loop, close file descriptors
    for (i = 0; i < n_pipes; i++) {
        close(pipefd[i][0]);
        close(pipefd[i][1]);
    }

    // Also wait for the individual stages to finish executing
    int status;
    for (i = 0; i < n_cmds; i++) {
        if (waitpid(pids[i], &status, 0) < 0)
            unix_error("waitpid error");
    }

    // Set the signal mask to its original state before returning
    if (sigprocmask(SIG_SETMASK, &prev, NULL) < 0)
        unix_error("sigprocmask restore error");
}

/* 
 * eval - Evaluate the command line that the user has just typed in
 * 
 * If the user has requested a built-in command (quit, jobs, bg or fg)
 * then execute it immediately. Otherwise, fork a child process and
 * run the job in the context of the child. If the job is running in
 * the foreground, wait for it to terminate and then return.  Note:
 * each child process must have a unique process group ID so that our
 * background children don't receive SIGINT (SIGTSTP) from the kernel
 * when we type ctrl-c (ctrl-z) at the keyboard.  
 * (modified, new sections marked)
*/
void eval(char *cmdline) 
{
    char *argv[MAXARGS];                // buffer for execve below
    // "tokenizes" the cmdline arguments into argv, checks for an & for bg
    int bg = parseline(cmdline, argv);  
    
    if (argv[0] == NULL)  // ignore empty line
        return;        

    if (builtin_cmd(argv)) // handle builtins first
        return;      
    
// new code section (below)
    int pipe_present = 0;
    int i;
    for (i = 0; argv[i] != NULL; i++) {   // Simple iteration through parameters to check if there is a pipe
        if (!strcmp(argv[i], "|")) {
            pipe_present = 1;
            break;
        }
    }
    
    if (pipe_present) { // If there is a pipe in the command, deal with it
        do_pipeline(argv);
        return;
    }
    
    // Deal with the possible redirects
    char *cmd_argv[MAXARGS];
    char *infile = NULL, *outfile = NULL, *errfile = NULL; // Set these to null before passing
    int append = 0;

    parse_redirects(argv, cmd_argv, &infile, &outfile, &errfile, &append);

    if (cmd_argv[0] == NULL) {
        // Nothing to execute for the given command
        return;
    }
// end of first new code section
    
    // set up all the signal handlers
    sigset_t mask_all, mask_one, prev;
    
    sigemptyset(&mask_one);
    sigaddset(&mask_one, SIGCHLD);
    sigfillset(&mask_all);

    // block SIGCHLD to prevent problems with addjob 
    if (sigprocmask(SIG_BLOCK, &mask_one, &prev) < 0)
        unix_error("sigprocmask error");
    
    pid_t pid;
    pid = fork();
    
    if (pid < 0) {
        unix_error("fork error");
    }
    else if (pid == 0) {
        if (setpgid(0, 0) < 0)          // put child in seperate process group (so signals target it)
            unix_error("setpgid error");

        if (sigprocmask(SIG_SETMASK, &prev, NULL) < 0)  // unblock signals for the child
            unix_error("sigprocmask child error");

// Second new code section (below), specifically to deal with redirects
        if (infile != NULL) {                   // for stdin redirect, "<"
            int file_d_in = open(infile, O_RDONLY);
            
            if (file_d_in < 0) {
                printf("%s: No file or directory named\n", infile);
                exit(1);
            }
            
            if (dup2(file_d_in, STDIN_FILENO) < 0)
                unix_error("dup2 stdin error");
            
            close(file_d_in);
        }

        // for stdout redirect, ">" or ">>"
        if (outfile != NULL) {
            int flags = O_WRONLY | O_CREAT;
            
            if (append)             // Either append or truncate the command
                flags |= O_APPEND;
            else
                flags |= O_TRUNC;

            int file_d_out = open(outfile, flags, S_IRWXU|S_IRWXG|S_IRWXO); // given flags
            if (file_d_out < 0) {
                printf("%s: Cannot open for writing\n", outfile);
                exit(1);
            }
            if (dup2(file_d_out, STDOUT_FILENO) < 0)
                unix_error("dup2 stdout error");
            close(file_d_out);
        }

        // for stderr redirect, "2>"
        if (errfile != NULL) {
            int file_d_err = open(errfile, O_WRONLY|O_CREAT|O_TRUNC, S_IRWXU|S_IRWXG|S_IRWXO); // given flags 
            if (file_d_err < 0) {
                printf("%s: Cannot open for writing\n", errfile);
                exit(1);
            }
            if (dup2(file_d_err, STDERR_FILENO) < 0)
                unix_error("dup2 stderr error");
            close(file_d_err);
        }
// end of second new code section

        if (execve(cmd_argv[0], cmd_argv, environ) < 0) { // finally, execute the program (modified to use cmd_argv)
            printf("%s: Command not found\n", argv[0]);
            exit(0);
        }
    }

    // add job w/ info, restore the mask
    int state;
    if (bg)		// set state appropriately, if & was used
    	state = BG;
    else
    	state = FG;
    	
    addjob(jobs, pid, state, cmdline);

    if (sigprocmask(SIG_SETMASK, &prev, NULL) < 0) // unblock SIGCHLD
        unix_error("sigprocmask parent restore error");

    if (bg) {
        struct job_t *job = getjobpid(jobs, pid);
        printf("[%d] (%d) %s", job->jid, job->pid, job->cmdline);
    } 
    else {
        // wait til its not in fg
        waitfg(pid);
    }
}

/* 
 * builtin_cmd - If the user has typed a built-in command then execute
 *    it immediately.  
 */
int builtin_cmd(char **argv) 
{
    if (!strcmp(argv[0], "quit")) {      // If user wants to quit, exit(0)
        exit(0);
    } 
    else if (!strcmp(argv[0], "jobs")) { // list jobs if they want jobs
        listjobs(jobs);
        return 1;
    } 
    else if (!strcmp(argv[0], "bg") || !strcmp(argv[0], "fg")) { // bg/fg, use helper function
        do_bgfg(argv);
        return 1;
    } 
    else if (!strcmp(argv[0], "&")) { // if user inputs "&" (no command before), skip 
        return 1;
    }
    return 0;
}

/* 
 * parse_jid_pid - (custom) helper for do_bgfg, not explicitely needed (just easier to comprehend)
 *      Allows for parsing of the given pid/jid
 */
static int parse_jid_pid(char *s, pid_t *out_pid, int *out_jid)
{
    if (s == NULL) // no argument, return 0
        return 0;

    if (s[0] == '%') {    // parse as JID if begins with %
        char *endp;
        long v = strtol(s+1, &endp, 10); // convert str to long
        if (*endp != '\0')  // return if the endpoint isnt proper
            return -1;

        *out_pid = 0;
        *out_jid = (int)v;  // set pid and jid accordingly (cast long v to int)
        return 1;           // 1 indicates JID
    } 
    else if (isdigit((unsigned char)s[0])) { // else parse PID (double check it starts with a digit)
        char *endp;
        long v = strtol(s, &endp, 10);  // exactly the same logic as above,
        if (*endp != '\0') 
            return -1;

        *out_pid = (pid_t)v;            // just set pid to variable v instead
        *out_jid = 0;
        return 2;                       // return 2 to indicate PID
    }
    return -1;  // -1 indicates error
}

/* 
 * do_bgfg - Execute the builtin bg and fg commands
 */
void do_bgfg(char **argv) 
{
    if (argv[1] == NULL) { // user only typed "bg" or "fg", no pid/jid
        printf("%s command requires PID or %%jobid argument\n", argv[0]);
        return;
    }

    pid_t pid = 0; // setup pid, jid
    int jid = 0;

    // Check if pid/jid given is real with helper function (declutters, easier type handling)
    int type = parse_jid_pid(argv[1], &pid, &jid);

    if (type == 0) {
        printf("%s command requires PID or %%jobid argument\n", argv[0]);
        return;
    }
    if (type == -1) { // not a pid/jid
        printf("%s: argument must be a PID or %%jobid\n", argv[0]);
        return;
    }

    struct job_t *job = NULL;
    if (type == 1) {               // if input is JID
        job = getjobjid(jobs, jid);// set job accordingly
        if (job == NULL) {
            printf("%%%d: No such job\n", jid);
            return;
        }
    } 
    else {                         // if input is PID (type equals 2)
        job = getjobpid(jobs, pid);// set job accordiongly
        if (job == NULL) {
            printf("(%d): No such process\n", (int)pid);
            return;
        }
    }

    // now send SIGCONT to the process group
    if (kill(-job->pid, SIGCONT) < 0)
        unix_error("kill (SIGCONT) error");

    if (!strcmp(argv[0], "fg")) { // if user wanted fg,
        job->state = FG;          // set job to fg
        waitfg(job->pid);
    } 
    else {                      // else set it to bg
        job->state = BG;
        printf("[%d] (%d) %s", job->jid, job->pid, job->cmdline); // and print jid, pid, cmdline
    }
}


/* 
 * waitfg - Block until process pid is no longer the foreground process
 */
void waitfg(pid_t pid)
{
    // Loop until the pid is no longer the foreground job.
    // Use a small sleep to allow SIGCHLD handler to update job state.
    while (pid != 0 && fgpid(jobs) == pid) {
        usleep(10000);                      // 10 ms wait
    }
}


/*****************
 * Signal handlers
 *****************/

/* 
 * sigchld_handler - The kernel sends a SIGCHLD to the shell whenever
 *     a child job terminates (becomes a zombie), or stops because it
 *     received a SIGSTOP or SIGTSTP signal. The handler reaps all
 *     available zombie children, but doesn't wait for any other
 *     currently running children to terminate.  
 */
void sigchld_handler(int sig)
{
    int olderrno = errno; // save error number
    int status;
    pid_t pid;

    // wait for any child process, return immediately if no child has exited or return if a child has been stopped
    pid = waitpid(-1, &status, WNOHANG | WUNTRACED);

    if (pid < 0 && errno != ECHILD) { // check if waitpid had an error (no child to wait for)
        unix_error("waitpid error");
    }  
    if (pid > 0) {
        int jid = pid2jid(pid);
        if (WIFEXITED(status)) {  // if child exits normally,
            deletejob(jobs, pid); // remove from joblist
        } 
        else if (WIFSIGNALED(status)) {// if uncaught signal killed child 
            int s = WTERMSIG(status);    // determine what signal killed it
            printf("Job [%d] (%d) terminated by signal %d\n", jid, (int)pid, s);
            deletejob(jobs, pid);        // rm from joblist

        } 
        else if (WIFSTOPPED(status)) { // if child was stopped
            int s = WSTOPSIG(status);    // determine stopping signal
            printf("Job [%d] (%d) stopped by signal %d\n", jid, (int)pid, s);
            
            struct job_t *j = getjobpid(jobs, pid); // get job id
            if (j) j->state = ST;                   // update state to stopped
        }
    }
    // if pid is 0, theres no children. pid < 0 is error (ignore)

    errno = olderrno; // ensure original error no stays
}

/* 
 * sigint_handler - The kernel sends a SIGINT to the shell whenver the
 *    user types ctrl-c at the keyboard.  Catch it and send it along
 *    to the foreground job.  
 */
void sigint_handler(int sig) 
{
    pid_t pid = fgpid(jobs);  // Similar setup to sigchld handler. get pid, kill
    if (pid != 0) {           // Use -pid to kill process group, send sigint
        if (kill(-pid, SIGINT) < 0)
            unix_error("kill (SIGINT) error");
    }
}

/*
 * sigtstp_handler - The kernel sends a SIGTSTP to the shell whenever
 *     the user types ctrl-z at the keyboard. Catch it and suspend the
 *     foreground job by sending it a SIGTSTP.  
 */
void sigtstp_handler(int sig) 
{
    pid_t pid = fgpid(jobs); // very similar to sigint handler, get pid
    if (pid != 0) {
        if (kill(-pid, SIGTSTP) < 0) // and kill with -pid, send SIGTSTP
            unix_error("kill (SIGTSTP) error");
    }
}


/********************
 * End signal handlers
 ********************/
