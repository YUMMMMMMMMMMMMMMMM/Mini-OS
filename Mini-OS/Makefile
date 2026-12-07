# ==============================================================================
# Makefile - Mini-OS Memory Management Module (CpE 3106)
# ==============================================================================

# Compiler and strict C11 flags
CC       := gcc
CFLAGS   := -std=c11 -Wall -Wextra -Wpedantic -O2 -Iinclude
LDFLAGS  :=

# Directory layout
SRC_DIR  := src
INC_DIR  := include
OBJ_DIR  := build
BIN_DIR  := bin

# Source, object, and header dependencies
SRCS     := $(wildcard $(SRC_DIR)/*.c)
OBJS     := $(patsubst $(SRC_DIR)/%.c,$(OBJ_DIR)/%.o,$(SRCS))
HDRS     := $(wildcard $(INC_DIR)/*.h)

# Platform-specific shell, binary extension, and directory/clean commands
ifeq ($(OS),Windows_NT)
    SHELL     := cmd.exe
    TARGET    := $(BIN_DIR)/mm_module.exe
    MKDIR_OBJ := if not exist "$(OBJ_DIR)" mkdir "$(OBJ_DIR)"
    MKDIR_BIN := if not exist "$(BIN_DIR)" mkdir "$(BIN_DIR)"
    CLEAN_CMD := if exist "$(OBJ_DIR)" rmdir /s /q "$(OBJ_DIR)" & if exist "$(BIN_DIR)" rmdir /s /q "$(BIN_DIR)"
    RUN_BIN   := $(BIN_DIR)\mm_module.exe
else
    TARGET    := $(BIN_DIR)/mm_module
    MKDIR_OBJ := mkdir -p $(OBJ_DIR)
    MKDIR_BIN := mkdir -p $(BIN_DIR)
    CLEAN_CMD := rm -rf $(OBJ_DIR) $(BIN_DIR)
    RUN_BIN   := ./$(TARGET)
endif

.PHONY: all run clean

# Default target: build the executable
all: $(TARGET)

# Link all object files into the final binary
$(TARGET): $(OBJS)
	@$(MKDIR_BIN)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)

# Compile each .c module into build/<name>.o (rebuild if any header changes)
$(OBJ_DIR)/%.o: $(SRC_DIR)/%.c $(HDRS)
	@$(MKDIR_OBJ)
	$(CC) $(CFLAGS) -c $< -o $@

# Build and launch the interactive simulator
run: all
	$(RUN_BIN)

# Remove all compiled object files and binaries
clean:
	$(CLEAN_CMD)
