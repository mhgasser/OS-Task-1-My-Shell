/*
 * myshell.cpp
 * A simple Unix shell with built-in commands,
 * I/O redirection, background execution, and batch mode.
 */

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <cstring>
#include <cstdlib>
#include <unistd.h>
#include <sys/wait.h>
#include <sys/types.h>
#include <dirent.h>
#include <fcntl.h>

using namespace std;

// Stores environment variables for the shell
map<string, string> envVars;

void initEnv()
{
    char *pwd = getcwd(nullptr, 0);
    if (pwd) { envVars["PWD"] = pwd; free(pwd); }

    const char *path = getenv("PATH");
    envVars["PATH"] = path ? path : "/usr/bin:/bin";
}

vector<string> tokenise(const string &line)
{
    vector<string> tokens;
    istringstream iss(line);
    string tok;
    while (iss >> tok) tokens.push_back(tok);
    return tokens;
}

void cmd_cd(const vector<string> &args)
{
    if (args.size() < 2) {
        cout << envVars["PWD"] << "\n";
        return;
    }
    if (chdir(args[1].c_str()) != 0) {
        perror("cd");
        return;
    }
    char *cwd = getcwd(nullptr, 0);
    if (cwd) {
        envVars["PWD"] = cwd;
        setenv("PWD", cwd, 1);
        free(cwd);
    }
}

void cmd_dir(const vector<string> &args, int outFd)
{
    const char *path = (args.size() >= 2) ? args[1].c_str() : ".";
    DIR *dp = opendir(path);
    if (!dp) { perror("dir"); return; }

    struct dirent *entry;
    while ((entry = readdir(dp)) != nullptr) {
        string line = string(entry->d_name) + "\n";
        write(outFd, line.c_str(), line.size());
    }
    closedir(dp);
}

void cmd_environ(int outFd)
{
    for (const auto &kv : envVars) {
        string line = kv.first + "=" + kv.second + "\n";
        write(outFd, line.c_str(), line.size());
    }
}

void cmd_set(const vector<string> &args)
{
    if (args.size() < 3) {
        cerr << "Usage: set VARIABLE VALUE\n";
        return;
    }
    envVars[args[1]] = args[2];
    setenv(args[1].c_str(), args[2].c_str(), 1);
}

void cmd_echo(const vector<string> &args, int outFd)
{
    string out;
    for (size_t i = 1; i < args.size(); ++i) {
        if (i > 1) out += " ";
        out += args[i];
    }
    out += "\n";
    write(outFd, out.c_str(), out.size());
}

void cmd_help(int outFd)
{
    const char *manual =
        "=== myshell User Manual ===\n\n"
        "  cd [DIRECTORY]        Change directory. No arg = print current dir.\n"
        "  dir DIRECTORY         List contents of DIRECTORY.\n"
        "  environ               Print all environment variables.\n"
        "  set VARIABLE VALUE    Set (or create) an environment variable.\n"
        "  echo [COMMENT]        Print COMMENT to screen.\n"
        "  help                  Show this manual.\n"
        "  pause                 Pause until Enter is pressed.\n"
        "  quit                  Exit the shell.\n\n"
        "  I/O Redirection:\n"
        "    cmd < infile        Redirect stdin from infile.\n"
        "    cmd > outfile       Redirect stdout to outfile (truncate).\n"
        "    cmd >> outfile      Redirect stdout to outfile (append).\n\n"
        "  Background Execution:\n"
        "    cmd &               Run cmd in background.\n\n"
        "  Any other input is treated as an external program and executed.\n";

    // Pipe the manual text through 'more' for paged viewing
    int pipefd[2];
    if (pipe(pipefd) == 0) {
        pid_t pid = fork();
        if (pid == 0) {
            close(pipefd[1]);
            dup2(pipefd[0], STDIN_FILENO);
            if (outFd != STDOUT_FILENO) dup2(outFd, STDOUT_FILENO);
            close(pipefd[0]);
            execlp("more", "more", nullptr);
            execlp("cat", "cat", nullptr);
            _exit(1);
        } else if (pid > 0) {
            close(pipefd[0]);
            write(pipefd[1], manual, strlen(manual));
            close(pipefd[1]);
            waitpid(pid, nullptr, 0);
        } else {
            write(outFd, manual, strlen(manual));
        }
    } else {
        write(outFd, manual, strlen(manual));
    }
}

void cmd_pause()
{
    cout << "Press Enter to continue..." << flush;
    string dummy;
    getline(cin, dummy);
}

// Runs an external program using fork/exec
void execExternal(vector<string> &args,
                  int inFd, int outFd, bool background)
{
    vector<char *> argv;
    for (auto &a : args) argv.push_back(const_cast<char *>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        perror("fork");
        return;
    }
    if (pid == 0) {
        // Child process: set up redirections and run the program
        if (inFd != STDIN_FILENO) {
            dup2(inFd, STDIN_FILENO);
            close(inFd);
        }
        if (outFd != STDOUT_FILENO) {
            dup2(outFd, STDOUT_FILENO);
            close(outFd);
        }
        execvp(argv[0], argv.data());
        perror(argv[0]);
        _exit(1);
    }
    if (!background) {
        waitpid(pid, nullptr, 0);
    } else {
        cout << "[" << pid << "] running in background\n";
    }
}

// Parses one command line and dispatches it
void runLine(const string &line)
{
    if (line.empty()) return;

    vector<string> tokens = tokenise(line);
    if (tokens.empty()) return;

    // Check for background execution (&)
    bool background = false;
    if (tokens.back() == "&") {
        background = true;
        tokens.pop_back();
        if (tokens.empty()) return;
    }

    // Parse I/O redirection tokens
    int inFd  = STDIN_FILENO;
    int outFd = STDOUT_FILENO;

    vector<string> args;
    for (size_t i = 0; i < tokens.size(); ++i) {
        if (tokens[i] == "<" && i + 1 < tokens.size()) {
            inFd = open(tokens[++i].c_str(), O_RDONLY);
            if (inFd < 0) { perror("open input"); return; }
        } else if (tokens[i] == ">>" && i + 1 < tokens.size()) {
            outFd = open(tokens[++i].c_str(),
                         O_WRONLY | O_CREAT | O_APPEND, 0644);
            if (outFd < 0) { perror("open output"); return; }
        } else if (tokens[i] == ">" && i + 1 < tokens.size()) {
            outFd = open(tokens[++i].c_str(),
                         O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (outFd < 0) { perror("open output"); return; }
        } else {
            args.push_back(tokens[i]);
        }
    }

    if (args.empty()) return;

    const string &cmd = args[0];

    // Dispatch to built-in commands or external execution
    if (cmd == "quit") {
        if (inFd  != STDIN_FILENO)  close(inFd);
        if (outFd != STDOUT_FILENO) close(outFd);
        exit(0);
    } else if (cmd == "cd") {
        cmd_cd(args);
    } else if (cmd == "dir") {
        cmd_dir(args, outFd);
    } else if (cmd == "environ") {
        cmd_environ(outFd);
    } else if (cmd == "set") {
        cmd_set(args);
    } else if (cmd == "echo") {
        cmd_echo(args, outFd);
    } else if (cmd == "help") {
        cmd_help(outFd);
    } else if (cmd == "pause") {
        cmd_pause();
    } else {
        execExternal(args, inFd, outFd, background);
    }

    if (inFd  != STDIN_FILENO)  close(inFd);
    if (outFd != STDOUT_FILENO) close(outFd);
}

int main(int argc, char *argv[])
{
    initEnv();

    istream *input = &cin;
    ifstream batchFile;
    bool interactive = true;

    // If a batch file is provided, read commands from it
    if (argc >= 2) {
        batchFile.open(argv[1]);
        if (!batchFile.is_open()) {
            cerr << "Cannot open batch file: " << argv[1] << "\n";
            return 1;
        }
        input = &batchFile;
        interactive = false;
    }

    string line;
    while (true) {
        if (interactive) {
            cout << envVars["PWD"] << " $ " << flush;
        }
        if (!getline(*input, line)) break;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        runLine(line);
    }

    return 0;
}
