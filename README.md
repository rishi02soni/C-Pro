# CampusFlow — Student Management System

A full-stack student administration demo with a **C backend**, SQLite persistence, and a responsive HTML/CSS/JavaScript frontend.

## Features
- Admin login and server-side session cookie
- Student create, list, search, update and delete
- Duplicate roll-number validation
- Dashboard totals: students, active students, courses and present-today count 
- Attendance marking (Present / Absent / Late), one record per student per date
- SQLite persistence with foreign keys and WAL mode
- Responsive interface for desktop, tablet and mobile   

## Requirements 
- Linux, macOS, or Windows via WSL2
- GCC or Clang
- SQLite development headers/library (`libsqlite3-dev` on Debian/Ubuntu)  
- Make (optional; direct compiler command is provided)

## Run on Ubuntu / WSL2
```bash
sudo apt update
sudo apt install build-essential libsqlite3-dev
cd student-management-system
make
./campusflow
```
Open **http://localhost:8080**.

Default demo login:
- Username: `admin`
- Password: `admin123`

Stop the server with `Ctrl+C`. The database `students.db` is created automatically in the current directory and persists between runs.

## Run on macOS
Install Xcode Command Line Tools and SQLite if needed:
```bash
xcode-select --install
brew install sqlite
make
./campusflow
```

## Run without Make
```bash
gcc -std=c11 -O2 -D_GNU_SOURCE server.c -o campusflow -lsqlite3 -lpthread
./campusflow
```

## Project structure
```text
student-management-system/
├── server.c
├── Makefile
├── README.md
└── public/
    ├── index.html
    ├── styles.css
    └── app.js
```

## Important production hardening
This is a complete runnable educational starter, not an internet-hardened deployment. Before exposing it publicly:
1. Replace the demo login and implement salted password hashing (Argon2id/bcrypt/PBKDF2); do not store plaintext passwords.
2. Add CSRF protection, login rate limiting, secure random session tokens, session rotation, HTTPS and `Secure` cookies.
3. Put the server behind a maintained reverse proxy; add request-size limits, robust HTTP parsing, structured logging and graceful shutdown.
4. Add role/permission management, audit logs, backups, migrations and automated tests.
5. Configure a non-default admin account through a secure setup flow and change the default credentials immediately.

The included minimal HTTP server is intended for local development and demonstration. Do not expose port 8080 directly to the public internet.
