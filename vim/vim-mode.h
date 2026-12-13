#define true 1
#define false 0
#define VIM_GROWTH_REPEAT_MAX 10000

typedef enum VimState {
  VIM_STATE_Command,
  VIM_STATE_Default = VIM_STATE_Command,
  VIM_STATE_Insert,
  VIM_STATE_Replace,
  VIM_STATE_Visual,
} VimState;

typedef enum VimSubCommand {
  VIM_SUBCMD_None = '\0',
  VIM_SUBCMD_c    = 'c',
  VIM_SUBCMD_g    = 'g',
  VIM_SUBCMD_y    = 'y',
  VIM_SUBCMD_d    = 'd',
  VIM_SUBCMD_r    = 'r',
  VIM_SUBCMD_Z    = 'Z',
  VIM_SUBCMD_z    = 'z',
  VIM_SUBCMD_dg   = '@',
  VIM_SUBCMD_ci   = '`',
  VIM_SUBCMD_f    = 'f',
  VIM_SUBCMD_F    = 'F',
  VIM_SUBCMD_t    = 't',
  VIM_SUBCMD_T    = 'T',
  VIM_SUBCMD_df   = 240,
  VIM_SUBCMD_yf   = 241,
  VIM_SUBCMD_dt   = 242, 
  VIM_SUBCMD_yt   = 243,
  VIM_SUBCMD_yg   = 244,
  VIM_SUBCMD_dF   = 245,
  VIM_SUBCMD_yF   = 246,
  VIM_SUBCMD_dT   = 247,
  VIM_SUBCMD_yT   = 248,
  VIM_SUBCMD_cF   = 249,
  VIM_SUBCMD_cT   = 250,
  VIM_SUBCMD_cg   = 251,
} VimSubCommand;

typedef struct VimProcessorState {
  VimState state;
  VimSubCommand sub_cmd;
  uint32_t visual_line_mode;  // we don't want to reimplement visual mode twice, so it's just a flag
  uint64_t visual_line_mode_origin_offset;
  uint64_t insert_session_start_offset;
  uint32_t insert_session_start_valid;
  uint32_t repeat;
  Vec4f default_color;
  Vec4f ins_color;
  Vec4f repl_color;
  Vec4f vis_color;
  Vec4f cmd_cursor_color;
  Vec4f ins_cursor_color;
} VimProcessorState;

typedef struct VimCmdBufferEntry {
  struct VimCmdBufferEntry* next;
  EditorCmd cmd;
} VimCmdBufferEntry;

typedef struct VimCmdBufferList {
  VimCmdBufferEntry* first;
  VimCmdBufferEntry* last;
  uint64_t count;
} VimCmdBufferList;

// Data structure macros (mostly borrowed from RADDBG).
#define CheckNil(nil,p) ((p) == 0 || (p) == nil)
#define SetNil(nil,p) ((p) = nil)

#define EachNode(T, it, first) (T *it = first; it != 0; it = it->next)

#define SLLQueuePush_NZ(nil,f,l,n,next) (CheckNil(nil,f)?\
((f)=(l)=(n),SetNil(nil,(n)->next)):\
((l)->next=(n),(l)=(n),SetNil(nil,(n)->next)))

#define SLLQueuePush(f,l,n) SLLQueuePush_NZ(0,f,l,n,next)

void vim_populate_colors(EditorCtx* ctx, VimProcessorState* vim_state) {
  Temp scratch = scratch_begin(NULL);
  KeyedConfigValue cfg_value = {0};
  String8 key = str8_lit("editor.colors.tray");
  config_query_config_value(scratch.arena, &key, &cfg_value);
  if (cfg_value.sort == CFG_SORT_Vec4fColor) {
    vim_state->default_color = cfg_value.value.vec4f;
  }
  key = str8_lit("diff.colors.ins");
  config_query_config_value(scratch.arena, &key, &cfg_value);
  if (cfg_value.sort == CFG_SORT_Vec4fColor) {
    vim_state->ins_color = cfg_value.value.vec4f;
  }
  key = str8_lit("diff.colors.del");
  config_query_config_value(scratch.arena, &key, &cfg_value);
  if (cfg_value.sort == CFG_SORT_Vec4fColor) {
    vim_state->repl_color = cfg_value.value.vec4f;
  }
  key = str8_lit("editor.colors.highlight_line_edit");
  config_query_config_value(scratch.arena, &key, &cfg_value);
  if (cfg_value.sort == CFG_SORT_Vec4fColor) {
    vim_state->vis_color = cfg_value.value.vec4f;
  }
  key = str8_lit("editor.colors.cursor");
  config_query_config_value(scratch.arena, &key, &cfg_value);
  if (cfg_value.sort == CFG_SORT_Vec4fColor) {
    vim_state->ins_cursor_color = cfg_value.value.vec4f;
  }
  key = str8_lit("editor.colors.vim_cursor_color");
  config_query_config_value(scratch.arena, &key, &cfg_value);
  if (cfg_value.sort == CFG_SORT_Vec4fColor) {
    vim_state->cmd_cursor_color = cfg_value.value.vec4f;
  }
  scratch_end(scratch);
}

// Helpers to insert into vim command buffer.
void push_vim_cmd_entry(Arena* arena, VimCmdBufferList* lst, EditorCmd* cmd) {
  VimCmdBufferEntry* entry = push_array(arena, VimCmdBufferEntry, 1);
  entry->cmd = *cmd;
  SLLQueuePush(lst->first, lst->last, entry);
  ++lst->count;
}

void vim_change_state(VimProcessorState* vim_state, VimState next_state);

void vim_push_operator_motion(Arena* arena, EditorCtx* ctx, VimCmdBufferList* cmd_lst, EditorCmd* cmd, VimProcessorState* vim_state, VimSubCommand op, uint32_t motion) {
  uint32_t extend_motion = 0;
  if (motion == ED_NavMatchingEncloser) {
    EditorCursorArray cursors = {0};
    ed_cursor_ranges(arena, ctx, &cursors);
    if (cursors.size == 1) {
      EditorOffsetRange range = {0};
      range.first_off = cursors.array[0].cursor_off;
      range.last_off = range.first_off + 1;
      String8 character = {0};
      ed_string_at_range(arena, ctx, &range, &character);
      if (character.size == 1 && (character.str[0] == '(' || character.str[0] == '[' || character.str[0] == '{')) {
        extend_motion = ED_NavRight;
      } else if (character.size == 1 && (character.str[0] == ')' || character.str[0] == ']' || character.str[0] == '}')) {
        extend_motion = ED_NavLeft;
      }
    }
  }

  cmd->cmd = motion;
  cmd->flags = ED_FLG_UpdateSelection;
  cmd->byte_offsets.array = 0;
  cmd->byte_offsets.size = 0;
  push_vim_cmd_entry(arena, cmd_lst, cmd);
  if (extend_motion != 0) {
    cmd->cmd = extend_motion;
    cmd->flags = ED_FLG_UpdateSelection;
    push_vim_cmd_entry(arena, cmd_lst, cmd);
  }

  cmd->flags = 0;
  if (op == VIM_SUBCMD_y) {
    EditorCursorArray cursors = {0};
    ed_cursor_ranges(arena, ctx, &cursors);
    uint64_t* cursor_offsets = push_array(arena, uint64_t, cursors.size);
    for EachIndex(i, cursors.size) {
      cursor_offsets[i] = cursors.array[i].cursor_off;
    }
    cmd->cmd = ED_RequestClipboardCopy;
    push_vim_cmd_entry(arena, cmd_lst, cmd);
    cmd->cmd = ED_SelectionClearSelections;
    push_vim_cmd_entry(arena, cmd_lst, cmd);
    cmd->cmd = ED_NavMoveCursorTo;
    cmd->byte_offsets.array = cursor_offsets;
    cmd->byte_offsets.size = cursors.size;
    push_vim_cmd_entry(arena, cmd_lst, cmd);
    vim_change_state(vim_state, VIM_STATE_Default);
  } else {
    cmd->cmd = ED_DelDeleteChar;
    push_vim_cmd_entry(arena, cmd_lst, cmd);
    if (op == VIM_SUBCMD_c) {
      vim_change_state(vim_state, VIM_STATE_Insert);
    } else {
      vim_change_state(vim_state, VIM_STATE_Default);
    }
  }
}

void flush_vim_cmd_list(EditorCtx* ctx, VimProcessorState* vim_state, VimCmdBufferList* lst) {
  uint64_t rep_count = 1;
  if (vim_state->repeat > 1 && lst->count != 0) {
    uint64_t content_size = ed_content_byte_count(ctx);
    uint64_t line_count = ed_line_count(ctx);
    uint64_t execution_limit = content_size + line_count + 1;
    uint32_t may_grow_buffer = 0;

    for EachNode(VimCmdBufferEntry, n, lst->first) {
      switch (n->cmd.cmd) {
      case ED_InsInsert:
      case ED_InsReplace:
      case ED_InsOverwriteInsertBuf:
      case ED_InsOpenLineBelow:
      case ED_InsOpenLineAbove:
      case ED_RequestClipboardPaste:
      case ED_RequestClipboardPasteBeforeCursor:
        may_grow_buffer = 1;
        break;
      }
    }

    if (may_grow_buffer) {
      execution_limit = VIM_GROWTH_REPEAT_MAX;
    }
    rep_count = FRED_Min(vim_state->repeat, execution_limit);
    vim_state->repeat = 0;
  }

  for (uint64_t i = 0; i < rep_count; ++i) {
    for EachNode(VimCmdBufferEntry, n, lst->first) {
      ed_push_command(ctx, &n->cmd);
    }
  }
}

// Various helpers.
#define ed_flag_remove(e, f) ((e) & (~(f)))

void vim_change_state(VimProcessorState* vim_state, VimState next_state) {
  if (vim_state->state != VIM_STATE_Visual || next_state != VIM_STATE_Visual) {
    vim_state->visual_line_mode = 0;
    vim_state->visual_line_mode_origin_offset = 0;
  }
  vim_state->state = next_state;
}

#define vim_insert_like(s) (s->state == VIM_STATE_Insert || s->state == VIM_STATE_Replace)

uint32_t vim_repeat_append(uint32_t repeat, uint32_t digit) {
  uint32_t max_repeat = (uint32_t)-1;
  if (repeat > (max_repeat - digit) / 10) {
    return max_repeat;
  }
  return repeat * 10 + digit;
}

void vim_esc(EditorCtx* ctx, VimProcessorState* vim_state) {
  // First, clear all selections.
  EditorCmd cmd = {0};
  cmd.cmd = ED_SelectionClearSelections;
  ed_push_command(ctx, &cmd);
  // If we were in command mode already, clear all the multi-cursors.
  if (vim_state->state == VIM_STATE_Command) {
    cmd.cmd = ED_MCDropCursors;
    ed_push_command(ctx, &cmd);
  }

  // Vim also has this behavior where moving from insert mode -> default mode
  // causes the cursor to nav left (but not navigate to previous line).
  if (vim_state->state == VIM_STATE_Insert) {
    cmd.cmd = ED_NavLeftNoNLAdvance;
    ed_push_command(ctx, &cmd);
  }
  vim_change_state(vim_state, VIM_STATE_Default);
  vim_state->sub_cmd = VIM_SUBCMD_None;
  vim_state->repeat = 0;
  vim_state->visual_line_mode = 0;
  vim_state->visual_line_mode_origin_offset = 0;
  vim_state->insert_session_start_offset = 0;
  vim_state->insert_session_start_valid = 0;
}

// Returns false if there is more than one cursor
int current_cursor_offset(Arena* a, EditorCtx* ctx, uint64_t* out_offset) {
  EditorCursorArray cursors = {0};

  ed_cursor_ranges(a, ctx, &cursors);
  if (cursors.size != 1) return 0;

  *out_offset = cursors.array[0].cursor_off;
  return 1;
}

//Compare search_string with the character at a given position in the buffer
uint64_t compare_char(Arena *arena, EditorCtx *ctx, uint64_t pos, String8 search_string) {
  EditorOffsetRange current_range = {0};
  current_range.first_off = pos;
  current_range.last_off = pos + 1;
  String8 curr_char = {0};
  ed_string_at_range(arena, ctx, &current_range, &curr_char);
  return str8_compare(curr_char, search_string);
}

//Move num_cursors amount of cursors to given pos; number of positions should equal num_cursors
void move_to(Arena *arena, VimCmdBufferList *cmd_lst, EditorCmd *cmd, uint64_t *pos, uint64_t num_cursors) {
  
  cmd->cmd = ED_NavMoveCursorTo;
  cmd->byte_offsets.array = pos;
  cmd->byte_offsets.size = num_cursors;
  push_vim_cmd_entry(arena, cmd_lst, cmd);
}

//Add Update selection flag and then call move_to
void move_to_selection(Arena *arena, VimCmdBufferList *cmd_lst, EditorCmd *cmd, uint64_t *pos, uint64_t num_cursors) {
  cmd->flags = ED_FLG_UpdateSelection;
  move_to(arena, cmd_lst, cmd, pos, num_cursors);
}

//Given a cursor offset search for search_string on that line, search_forward == true check right else check left
uint64_t search_in_line(Arena *arena, EditorCtx *ctx, uint64_t cursor_offset, String8 search_string, int search_forward) {
    uint64_t current_line = ed_line_at_offset(ctx, cursor_offset);
    uint64_t move_to_byte = cursor_offset;
    
    EditorOffsetRange offset_range = {0};
    ed_byte_range_at_line(ctx, current_line, &offset_range);
    
    uint64_t direction = search_forward ? 1 : -1;
    uint64_t start = search_forward ? cursor_offset + 1 : cursor_offset - 1;
    uint64_t end =  search_forward ? offset_range.last_off : offset_range.first_off;
  
    for (;;) {
      if (compare_char(arena, ctx, start, search_string) == 0) {
        move_to_byte = start;
        break;
      }
      int should_continue = search_forward ? start <= end : start >= end;
      if (!should_continue) {
        break;
      }
      start = start + direction;
    }
    return move_to_byte;
}

void vim_visual_line_mode_update_selection(EditorCtx* ctx, VimProcessorState* vim_state) {
  uint64_t current_offset = 0;
  int64_t origin_line = 0;
  int64_t current_line = 0;
  EditorCmd cmd = {0};
  Temp scratch = scratch_begin(NULL);

  if (!current_cursor_offset(scratch.arena, ctx, &current_offset))
  {
    scratch_end(scratch);
    return;
  }

  origin_line  = ed_line_at_offset(ctx, vim_state->visual_line_mode_origin_offset);
  current_line = ed_line_at_offset(ctx, current_offset);

  cmd.cmd = ED_SelectionClearSelections;
  ed_push_command(ctx, &cmd);

  int at_or_below_origin_line = (current_line - origin_line) >= 0;

  cmd.cmd = ED_NavMoveCursorTo;
  cmd.byte_offsets.array = &vim_state->visual_line_mode_origin_offset;
  cmd.byte_offsets.size = 1;
  ed_push_command(ctx, &cmd);

  cmd.cmd = at_or_below_origin_line ? ED_NavBeginningOfLine : ED_NavEndOfLine;
  ed_push_command(ctx, &cmd);

  cmd.cmd = ED_NavMoveCursorTo;
  cmd.flags = ED_FLG_UpdateSelection;
  cmd.byte_offsets.array = &current_offset;
  ed_push_command(ctx, &cmd);

  cmd.cmd = !at_or_below_origin_line ? ED_NavBeginningOfLine : ED_NavEndOfLine;
  ed_push_command(ctx, &cmd);

  scratch_end(scratch);
}

void vim_process_vis(EditorCtx* ctx, VimProcessorState* vim_state, char c) {
  Temp scratch = scratch_begin(NULL);
  EditorCmd cmd = {0};
  VimCmdBufferList cmd_lst = {0};
  uint32_t captured_repeat = 0;
  // Preemptively clear the subcommand.
  VimSubCommand prev_sub_cmd = vim_state->sub_cmd;
  cmd.flags |= ED_FLG_UpdateSelection;
  vim_state->sub_cmd = VIM_SUBCMD_None;
  
  //fx and tx properties
  EditorCursorArray cursors = {0};
  String8 search_string = str8(&c, 1);
  uint64_t pos_offset = 0;
  switch (prev_sub_cmd) {
  case VIM_SUBCMD_t:
    pos_offset = -1;
  case VIM_SUBCMD_f:
    {
      ed_cursor_ranges(scratch.arena, ctx, &cursors);
      uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
      
      for EachIndex(i, cursors.size) {
        cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, 1) + pos_offset;
      }
      move_to(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size);
    }
    break; 
  case VIM_SUBCMD_T:
    pos_offset = 1;
  case VIM_SUBCMD_F:
    {
      ed_cursor_ranges(scratch.arena, ctx, &cursors);
      uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
      
      for EachIndex(i, cursors.size) {
        cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, 0) + pos_offset;
      }
      move_to(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size);
    }
    break;
  case VIM_SUBCMD_df:
    pos_offset = 1;
  case VIM_SUBCMD_dt: 
    {
      ed_cursor_ranges(scratch.arena, ctx, &cursors);
      uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
      
      for EachIndex(i, cursors.size) {
        cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, 1) + pos_offset;
      }
      move_to_selection(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size); 
      cmd.cmd = ED_RequestClipboardCut;
      push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
      break;
    }
  case VIM_SUBCMD_yf:
    pos_offset = 1;
  case VIM_SUBCMD_yt:
    {
      ed_cursor_ranges(scratch.arena, ctx, &cursors);
      uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
      
      //Gather initial cursor positions to return to
      EditorCursorArray cursors_base = {0};
      ed_cursor_ranges(scratch.arena, ctx, &cursors_base);
      uint64_t* cursor_base_positions = push_array_no_zero(scratch.arena, uint64_t, cursors_base.size);
      for EachIndex(i, cursors_base.size) {
        cursor_base_positions[i] = cursors_base.array[i].cursor_off;
      }
      
      for EachIndex(i, cursors.size) {
        cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, 1) + pos_offset;
      }
      
      move_to_selection(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size); 
      cmd.cmd = ED_RequestClipboardCopy;
      push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
      move_to(scratch.arena, &cmd_lst, &cmd, cursor_base_positions, cursors.size); 
    }
    break;
  default:
    // Command processing.
    switch (c) {
      // Capture repeats.
      case '1':
      case '2':
      case '3':
      case '4':
      case '5':
      case '6':
      case '7':
      case '8':
      case '9':
        vim_state->repeat = vim_repeat_append(vim_state->repeat, (uint32_t)(c - '0'));
        // Preserve whatever command we were processing.
        vim_state->sub_cmd = prev_sub_cmd;
        captured_repeat = 1;
        break;
        // Movement.
      case 'h':
        if (vim_state->visual_line_mode)
        {
          break;
        }
        cmd.cmd = ED_NavLeft;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'j':
        cmd.cmd = ED_NavLineDown;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'k':
        cmd.cmd = ED_NavLineUp;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'l':
        if (vim_state->visual_line_mode) {
          break;
        }
        cmd.cmd = ED_NavRight;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'H':
        {
          // Make the camera recenter.
          cmd.flags |= ED_FLG_ResetCamera;
          cmd.cmd = ED_NavCursorTopScreen;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        }
        break;
      case 'L':
        {
          // Make the camera recenter.
          cmd.flags |= ED_FLG_ResetCamera;
          cmd.cmd = ED_NavCursorBottomScreen;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        }
        break;
      case 'M':
        {
          // Make the camera recenter.
          cmd.flags |= ED_FLG_ResetCamera;
          cmd.cmd = ED_NavCursorCenterScreen;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        }
        break;
      case '0':
        if (vim_state->repeat != 0)
        {
          vim_state->repeat = vim_repeat_append(vim_state->repeat, 0);
          // Preserve whatever command we were processing.
          vim_state->sub_cmd = prev_sub_cmd;
          captured_repeat = 1;
        }
        else
        {
          cmd.cmd = ED_NavBeginningOfLine;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        }
        break;
      case '^':
        cmd.cmd = ED_NavFirstNonemptyOfLine;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case '_':
        if (vim_state->repeat > 0)
        {
          vim_state->repeat -= 1;
          cmd.cmd = ED_NavLineDown;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          captured_repeat = 1;
        }

        cmd.cmd = ED_NavFirstNonemptyOfLine;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case '$':
        cmd.cmd = ED_NavEndOfLine;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'G':
        if (vim_state->repeat != 0) {
          uint64_t line = FRED_Min(vim_state->repeat, ed_line_count(ctx));
          EditorOffsetRange line_range = {0};
          ed_byte_range_at_line(ctx, line, &line_range);
          uint64_t* target = push_array(scratch.arena, uint64_t, 1);
          *target = line_range.first_off;
          cmd.cmd = ED_NavMoveCursorTo;
          cmd.flags = ED_FLG_UpdateSelection;
          cmd.byte_offsets.array = target;
          cmd.byte_offsets.size = 1;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          cmd.cmd = ED_NavFirstNonemptyOfLine;
          cmd.flags = ED_FLG_UpdateSelection;
          cmd.byte_offsets.array = 0;
          cmd.byte_offsets.size = 0;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          vim_state->repeat = 0;
        } else {
          cmd.cmd = ED_NavContentEnd;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        }
        break;
      case 'g':
        if (prev_sub_cmd == VIM_SUBCMD_g) {
          if (vim_state->repeat != 0) {
            uint64_t line = FRED_Min(vim_state->repeat, ed_line_count(ctx));
            EditorOffsetRange line_range = {0};
            ed_byte_range_at_line(ctx, line, &line_range);
            uint64_t* target = push_array(scratch.arena, uint64_t, 1);
            *target = line_range.first_off;
            cmd.cmd = ED_NavMoveCursorTo;
            cmd.flags = ED_FLG_UpdateSelection;
            cmd.byte_offsets.array = target;
            cmd.byte_offsets.size = 1;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.cmd = ED_NavFirstNonemptyOfLine;
            cmd.flags = ED_FLG_UpdateSelection;
            cmd.byte_offsets.array = 0;
            cmd.byte_offsets.size = 0;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            vim_state->repeat = 0;
          } else {
            cmd.cmd = ED_NavContentBeginning;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
        } else {
          vim_state->sub_cmd = VIM_SUBCMD_g;
        }
        break;
      case '%':
        cmd.cmd = ED_NavMatchingEncloser;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'e': // FIXME: find correct behavior for 'e'.
      case 'w':
        cmd.cmd = ED_NavWordRight;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'E': // FIXME: find correct behavior for 'E'.
      case 'W':
        cmd.cmd = ED_NavChunkRight;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'b':
        cmd.cmd = ED_NavWordLeft;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'B':
        cmd.cmd = ED_NavChunkLeft;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case '}':
        cmd.cmd = ED_NavEmptyBlockDown;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case '{':
        cmd.cmd = ED_NavEmptyBlockUp;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
        // Insertion-like behavior.
      case 'i':
        vim_change_state(vim_state, VIM_STATE_Insert);
        break;
      case 'o':
        vim_change_state(vim_state, VIM_STATE_Insert);
        cmd.cmd = ED_InsOpenLineBelow;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'O':
        vim_change_state(vim_state, VIM_STATE_Insert);
        cmd.cmd = ED_InsOpenLineAbove;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'R':
        vim_change_state(vim_state, VIM_STATE_Replace);
        break;
        // Editing shortcuts.
      case 'u': // Redo will share the original shortcut.
        vim_change_state(vim_state, VIM_STATE_Default);
        cmd.cmd = ED_URTryUndo;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'd':
        if (vim_state->visual_line_mode) {
          uint64_t cursor_offset = 0;
          if (current_cursor_offset(scratch.arena, ctx, &cursor_offset)) {
            uint64_t origin_line = ed_line_at_offset(ctx, vim_state->visual_line_mode_origin_offset);
            uint64_t current_line = ed_line_at_offset(ctx, cursor_offset);
            uint64_t first_line = FRED_Min(origin_line, current_line);
            uint64_t line_count = FRED_Max(origin_line, current_line) - first_line + 1;
            EditorOffsetRange first_line_range = {0};
            ed_byte_range_at_line(ctx, first_line, &first_line_range);
            uint64_t* target = push_array(scratch.arena, uint64_t, 1);
            *target = first_line_range.first_off;

            cmd.cmd = ED_RequestClipboardCopy;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.cmd = ED_SelectionClearSelections;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.cmd = ED_NavMoveCursorTo;
            cmd.byte_offsets.array = target;
            cmd.byte_offsets.size = 1;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.byte_offsets.array = 0;
            cmd.byte_offsets.size = 0;
            cmd.cmd = ED_DelDeleteLine;
            for (uint64_t i = 0; i < line_count; ++i) {
              push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            }
            vim_state->repeat = 0;
          } else {
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
        } else {
          cmd.cmd = ED_DelDeleteChar;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        }
        vim_change_state(vim_state, VIM_STATE_Default);
        break;
      case 'x':
        vim_change_state(vim_state, VIM_STATE_Default);
        cmd.cmd = ED_RequestClipboardCut;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'c':
        cmd.cmd = ED_DelDeleteChar;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        // Pull into insert.
        vim_change_state(vim_state, VIM_STATE_Insert);
        break;
      case 'C':
        // The interaction here is to delete the selection and then delete the resulting
        // line contents.
        // Note: We want to make this 'chunky', so let's suppress history until the last
        // removal.
        cmd.cmd = ED_DelDeleteChar;
        cmd.flags = ED_FLG_SuppressHistory;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        // Remove the selection update so we can select the remainder of the line.
        cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
        cmd.cmd = ED_NavBeginningOfLine;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        cmd.cmd = ED_NavEndOfLine;
        cmd.flags |= ED_FLG_UpdateSelection;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        // Now delete it.
        cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
        // Enable history again.
        cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_SuppressHistory);
        cmd.cmd = ED_DelDeleteChar;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        // Pull into insert.
        vim_change_state(vim_state, VIM_STATE_Insert);
        break;
        // Search.
      case '/':
        cmd.cmd = ED_FindRequestFind;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case '*':
        cmd.cmd = ED_FindRequestFindWithSeed;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
        // Yank/Paste.
      case 'y':
        vim_change_state(vim_state, VIM_STATE_Default);
        cmd.cmd = ED_RequestClipboardCopy;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        // Also, clear the selections.
        cmd.cmd = ED_SelectionClearSelections;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'p':
        vim_change_state(vim_state, VIM_STATE_Default);
        cmd.cmd = ED_RequestClipboardPaste;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      case 'P':
        vim_change_state(vim_state, VIM_STATE_Default);
        cmd.cmd = ED_RequestClipboardPasteBeforeCursor;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
        // Visual mode engage!
      case 'v':
        vim_change_state(vim_state, VIM_STATE_Visual);
        break;
      case 'V':
        vim_state->visual_line_mode = 1;
        break;
      case 'z':
        if (prev_sub_cmd == VIM_SUBCMD_z) {
          cmd.cmd = ED_NavCenterCameraCursor;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        } else {
          vim_state->sub_cmd = VIM_SUBCMD_z;
        }
        break;
      case 'f':
        vim_state->sub_cmd = VIM_SUBCMD_f;
        break;
      case 'F':
        vim_state->sub_cmd = VIM_SUBCMD_F;
        break;
      case 't':
        vim_state->sub_cmd = VIM_SUBCMD_t;
        break;
      case 'T':
        vim_state->sub_cmd = VIM_SUBCMD_T;
        break;
    }
    break;
  }
    
  flush_vim_cmd_list(ctx, vim_state, &cmd_lst);
  // Keep repeats active if we're processing a subcommand or we processed a repeat.
  vim_state->repeat = vim_state->repeat *
      (captured_repeat || vim_state->sub_cmd != VIM_SUBCMD_None);

  scratch_end(scratch);
}

void vim_process_cmd(EditorCtx* ctx, VimProcessorState* vim_state, char c) {
  Temp scratch = scratch_begin(NULL);
  EditorCmd cmd = {0};
  VimCmdBufferList cmd_lst = {0};
  uint32_t captured_repeat = 0;
  // Preemptively clear the subcommand.
  VimSubCommand prev_sub_cmd = vim_state->sub_cmd;
  vim_state->sub_cmd = VIM_SUBCMD_None;

  uint64_t cursor_offset = 0;
  uint64_t pos_offset = 0;
  EditorCursorArray cursors = {0};
  String8 search_string = str8(&c, 1);
  switch (prev_sub_cmd) {
    case VIM_SUBCMD_r:
      cmd.cmd = ED_InsReplace;
      cmd.buf = str8(&c, 1);
      push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
      break;
    case VIM_SUBCMD_dF:
    case VIM_SUBCMD_yF:
    case VIM_SUBCMD_cF:
    case VIM_SUBCMD_dT:
    case VIM_SUBCMD_yT:
    case VIM_SUBCMD_cT:
      {
        int search_forward = prev_sub_cmd == VIM_SUBCMD_dT ||
            prev_sub_cmd == VIM_SUBCMD_yT || prev_sub_cmd == VIM_SUBCMD_cT;
        int64_t offset = (prev_sub_cmd == VIM_SUBCMD_dT ||
            prev_sub_cmd == VIM_SUBCMD_yT || prev_sub_cmd == VIM_SUBCMD_cT) ? 1 : 0;
        ed_cursor_ranges(scratch.arena, ctx, &cursors);
        uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
        uint64_t* base_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
        for EachIndex(i, cursors.size) {
          base_positions[i] = cursors.array[i].cursor_off;
          cursor_positions[i] = search_in_line(scratch.arena, ctx,
              cursors.array[i].cursor_off, search_string, search_forward) + offset;
        }
        move_to_selection(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size);
        if (prev_sub_cmd == VIM_SUBCMD_yF || prev_sub_cmd == VIM_SUBCMD_yT) {
          cmd.cmd = ED_RequestClipboardCopy;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          cmd.cmd = ED_SelectionClearSelections;
          cmd.flags = 0;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          move_to(scratch.arena, &cmd_lst, &cmd, base_positions, cursors.size);
        } else {
          cmd.cmd = ED_DelDeleteChar;
          cmd.flags = 0;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          if (prev_sub_cmd == VIM_SUBCMD_cF || prev_sub_cmd == VIM_SUBCMD_cT) {
            vim_change_state(vim_state, VIM_STATE_Insert);
          }
        }
      }
      break;
    case VIM_SUBCMD_t:
      pos_offset = -1;
    case VIM_SUBCMD_f:
      {
        String8 search_string = str8(&c, 1);
        EditorCursorArray cursors = {0};
        ed_cursor_ranges(scratch.arena, ctx, &cursors);
        uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
        
        for EachIndex(i, cursors.size) {
          cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, true) + pos_offset;
        }
        move_to(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size);
      }
      break; 
    case VIM_SUBCMD_T:
      pos_offset = 1;
    case VIM_SUBCMD_F:
      {
        String8 search_string = str8(&c, 1);
        EditorCursorArray cursors = {0};
        ed_cursor_ranges(scratch.arena, ctx, &cursors);
        uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
        
        for EachIndex(i, cursors.size) {
          cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, false) + pos_offset;
        }
        move_to(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size);
      }
      break;
    case VIM_SUBCMD_df:
      pos_offset = 1;
    case VIM_SUBCMD_dt: 
      {
        String8 search_string = str8(&c, 1);
        EditorCursorArray cursors = {0};
        ed_cursor_ranges(scratch.arena, ctx, &cursors);
        uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
        
        for EachIndex(i, cursors.size) {
          cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, true) + pos_offset;
        }
        move_to_selection(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size); 
        cmd.cmd = ED_RequestClipboardCut;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        break;
      }
    case VIM_SUBCMD_yf:
      pos_offset = 1;
    case VIM_SUBCMD_yt:
      {
        String8 search_string = str8(&c, 1);
        EditorCursorArray cursors = {0};
        EditorCursorArray cursors_base = {0};
        ed_cursor_ranges(scratch.arena, ctx, &cursors);
        ed_cursor_ranges(scratch.arena, ctx, &cursors_base);
        uint64_t* cursor_positions = push_array_no_zero(scratch.arena, uint64_t, cursors.size);
        uint64_t* cursor_base_positions = push_array_no_zero(scratch.arena, uint64_t, cursors_base.size);
        
        for EachIndex(i, cursors_base.size) {
          cursor_base_positions[i] = cursors_base.array[i].cursor_off;
        }
        
        for EachIndex(i, cursors.size) {
          cursor_positions[i] = search_in_line(scratch.arena, ctx, cursors.array[i].cursor_off, search_string, true) + pos_offset;
        }
        move_to_selection(scratch.arena, &cmd_lst, &cmd, cursor_positions, cursors.size); 
        cmd.cmd = ED_RequestClipboardCopy;
        push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
        move_to(scratch.arena, &cmd_lst, &cmd, cursor_base_positions, cursors.size); 
      }
      break;
    default:
      switch (c) {
        // Capture repeats.
        case '1':
        case '2':
        case '3':
        case '4':
        case '5':
        case '6':
        case '7':
        case '8':
        case '9':
        vim_state->repeat = vim_repeat_append(vim_state->repeat, (uint32_t)(c - '0'));
          // Preserve whatever command we were processing.
          vim_state->sub_cmd = prev_sub_cmd;
          captured_repeat = 1;
          break;
          // Movement.
        case 'h':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavLeft);
          } else {
            cmd.cmd = ED_NavLeft;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'j':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            // Since we're moving down we want to delete this line and delete a line again.
            // Suppress the first one so the undo groups them.
            cmd.cmd = ED_DelDeleteLine;
            cmd.flags = ED_FLG_SuppressHistory;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_SuppressHistory);
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else {
            cmd.cmd = ED_NavLineDown;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'k':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            EditorCursorArray cursors = {0};
            ed_cursor_ranges(scratch.arena, ctx, &cursors);
            if (cursors.size == 1) {
              uint64_t line = ed_line_at_offset(ctx, cursors.array[0].cursor_off);
              uint64_t first_line = line > 1 ? line - 1 : line;
              uint64_t line_count = line > 1 ? 2 : 1;
              uint64_t* target = push_array(scratch.arena, uint64_t, 1);
              EditorOffsetRange range = {0};
              ed_byte_range_at_line(ctx, first_line, &range);
              *target = range.first_off;
              cmd.cmd = ED_SelectionClearSelections;
              push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
              cmd.cmd = ED_NavMoveCursorTo;
              cmd.byte_offsets.array = target;
              cmd.byte_offsets.size = 1;
              push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
              cmd.cmd = ED_DelDeleteLine;
              cmd.byte_offsets.array = 0;
              cmd.byte_offsets.size = 0;
              for (uint64_t i = 0; i < line_count; ++i) {
                push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
              }
              vim_change_state(vim_state, VIM_STATE_Default);
            }
          } else {
            cmd.cmd = ED_NavLineUp;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'l':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavRight);
          } else {
            cmd.cmd = ED_NavRight;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'H':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavCursorTopScreen);
          } else {
            cmd.flags |= ED_FLG_ResetCamera;
            cmd.cmd = ED_NavCursorTopScreen;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'L':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavCursorBottomScreen);
          } else {
            cmd.flags |= ED_FLG_ResetCamera;
            cmd.cmd = ED_NavCursorBottomScreen;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'M':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavCursorCenterScreen);
          } else {
            cmd.flags |= ED_FLG_ResetCamera;
            cmd.cmd = ED_NavCursorCenterScreen;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case '0':
          // Process repeats first.
          if (vim_state->repeat != 0) {
            vim_state->repeat = vim_repeat_append(vim_state->repeat, 0);
            // Preserve whatever command we were processing.
            vim_state->sub_cmd = prev_sub_cmd;
            captured_repeat = 1;
          }
          else if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_NavBeginningOfLine;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Now we can delete the selection.
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavBeginningOfLine);
          } else {
            cmd.cmd = ED_NavBeginningOfLine;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case '^':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_NavFirstNonemptyOfLine;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Now we can delete the selection.
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavFirstNonemptyOfLine);
          } else {
            cmd.cmd = ED_NavFirstNonemptyOfLine;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case '_':
          if (vim_state->repeat > 0)
          {
            vim_state->repeat -= 1;
            cmd.cmd = ED_NavLineDown;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            captured_repeat = 1;
          }

          cmd.cmd = ED_NavFirstNonemptyOfLine;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case '$':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_NavEndOfLine;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Now we can delete the selection.
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_c) {
            cmd.cmd = ED_NavEndOfLine;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Now delete it.
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Pull into insert.
            vim_change_state(vim_state, VIM_STATE_Insert);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavEndOfLine);
          } else {
            cmd.cmd = ED_NavEndOfLine;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'G':
          if (vim_state->repeat != 0) {
            uint64_t line = FRED_Min(vim_state->repeat, ed_line_count(ctx));
            EditorOffsetRange line_range = {0};
            ed_byte_range_at_line(ctx, line, &line_range);
            uint64_t* target = push_array(scratch.arena, uint64_t, 1);
            *target = line_range.first_off;
            cmd.cmd = ED_NavMoveCursorTo;
            cmd.byte_offsets.array = target;
            cmd.byte_offsets.size = 1;
            if (prev_sub_cmd == VIM_SUBCMD_d) {
              cmd.flags |= ED_FLG_UpdateSelection;
            }
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.flags = 0;
            cmd.byte_offsets.array = 0;
            cmd.byte_offsets.size = 0;
            cmd.cmd = ED_NavFirstNonemptyOfLine;
            if (prev_sub_cmd == VIM_SUBCMD_d) {
              cmd.flags = ED_FLG_UpdateSelection;
            }
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            if (prev_sub_cmd == VIM_SUBCMD_d) {
              cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
              cmd.cmd = ED_DelDeleteChar;
              push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            }
            vim_state->repeat = 0;
          }
          else if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_NavContentEnd;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else {
            cmd.cmd = ED_NavContentEnd;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'g':
          if (prev_sub_cmd == VIM_SUBCMD_g) {
            if (vim_state->repeat != 0) {
              uint64_t line = FRED_Min(vim_state->repeat, ed_line_count(ctx));
              EditorOffsetRange line_range = {0};
              ed_byte_range_at_line(ctx, line, &line_range);
              uint64_t* target = push_array(scratch.arena, uint64_t, 1);
              *target = line_range.first_off;
              cmd.cmd = ED_NavMoveCursorTo;
              cmd.byte_offsets.array = target;
              cmd.byte_offsets.size = 1;
              push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
              vim_state->repeat = 0;
            } else {
              cmd.cmd = ED_NavContentBeginning;
              push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            }
          }
          else if (prev_sub_cmd == VIM_SUBCMD_dg) {
            cmd.cmd = ED_NavContentBeginning;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_yg || prev_sub_cmd == VIM_SUBCMD_cg) {
            VimSubCommand op = prev_sub_cmd == VIM_SUBCMD_yg ? VIM_SUBCMD_y : VIM_SUBCMD_c;
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, op, ED_NavContentBeginning);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_d) {
            vim_state->sub_cmd = VIM_SUBCMD_dg;
          }
          else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_state->sub_cmd = VIM_SUBCMD_yg;
          }
          else if (prev_sub_cmd == VIM_SUBCMD_c) {
            vim_state->sub_cmd = VIM_SUBCMD_cg;
          }
          else {
            vim_state->sub_cmd = VIM_SUBCMD_g;
          }
          break;
        case '%':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavMatchingEncloser);
          } else {
            cmd.cmd = ED_NavMatchingEncloser;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'e': // FIXME: find correct behavior for 'e'.
        case 'w':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_DelDeleteWord;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_c) {
            cmd.cmd = ED_DelDeleteWord;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            vim_change_state(vim_state, VIM_STATE_Insert);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_ci) {
            cmd.cmd = ED_NavWordStart;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Then select the end of the word.
            cmd.cmd = ED_NavWordEnd;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Delete.
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            vim_change_state(vim_state, VIM_STATE_Insert);
          }
          else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavWordRight);
          } else {
            cmd.cmd = ED_NavWordRight;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'E': // FIXME: find correct behavior for 'E'.
        case 'W':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_DelDeleteChunk;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          } else if (prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavChunkRight);
          } else {
            cmd.cmd = ED_NavChunkRight;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'b':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_DelBackspaceWord;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          } else if (prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavWordLeft);
          } else {
            cmd.cmd = ED_NavWordLeft;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'B':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_DelBackspaceChunk;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          } else if (prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavChunkLeft);
          } else {
            cmd.cmd = ED_NavChunkLeft;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case '}':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavEmptyBlockDown);
          } else {
            cmd.cmd = ED_NavEmptyBlockDown;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case '{':
          if (prev_sub_cmd == VIM_SUBCMD_d || prev_sub_cmd == VIM_SUBCMD_c || prev_sub_cmd == VIM_SUBCMD_y) {
            vim_push_operator_motion(scratch.arena, ctx, &cmd_lst, &cmd, vim_state, prev_sub_cmd, ED_NavEmptyBlockUp);
          } else {
            cmd.cmd = ED_NavEmptyBlockUp;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case ':':
          cmd.cmd = ED_NavRequestGotoLine;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
          // Insertion-like behavior.
        case 'i':
          if (prev_sub_cmd == VIM_SUBCMD_c) {
            vim_state->sub_cmd = VIM_SUBCMD_ci;
          }
          else {
            vim_change_state(vim_state, VIM_STATE_Insert);
          }
          break;
        case 'I':
          vim_change_state(vim_state, VIM_STATE_Insert);
          cmd.cmd = ED_NavFirstNonemptyOfLine;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'o':
          vim_change_state(vim_state, VIM_STATE_Insert);
          cmd.cmd = ED_InsOpenLineBelow;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'O':
          vim_change_state(vim_state, VIM_STATE_Insert);
          cmd.cmd = ED_InsOpenLineAbove;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'a':
          vim_change_state(vim_state, VIM_STATE_Insert);
          cmd.cmd = ED_NavRightNoNLAdvance;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'A':
          vim_change_state(vim_state, VIM_STATE_Insert);
          cmd.cmd = ED_NavEndOfLine;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'R':
          vim_change_state(vim_state, VIM_STATE_Replace);
          break;
          // Editing shortcuts.
        case 'u': // Redo will share the original shortcut.
          cmd.cmd = ED_URTryUndo;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'd':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            cmd.cmd = ED_RequestClipboardCopy;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.cmd = ED_DelDeleteLine;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else {
            vim_state->sub_cmd = VIM_SUBCMD_d;
          }
          break;
        case 'x':
          // Highlight the char in front.
          cmd.flags |= ED_FLG_UpdateSelection;
          cmd.cmd = ED_NavRight;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          // Cut it out.
          cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
          cmd.cmd = ED_RequestClipboardCut;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'D':
          cmd.cmd = ED_NavEndOfLine;
          cmd.flags |= ED_FLG_UpdateSelection;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          // Now delete it.
          cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
          cmd.cmd = ED_DelDeleteChar;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'C':
          cmd.cmd = ED_NavEndOfLine;
          cmd.flags |= ED_FLG_UpdateSelection;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          // Now delete it.
          cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
          cmd.cmd = ED_DelDeleteChar;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          // Pull into insert.
          vim_change_state(vim_state, VIM_STATE_Insert);
          break;
        case 'c':
          if (prev_sub_cmd == VIM_SUBCMD_c) {
            cmd.cmd = ED_NavBeginningOfLine;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Select entire line content.
            cmd.cmd = ED_NavEndOfLine;
            cmd.flags |= ED_FLG_UpdateSelection;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Delete it.
            cmd.flags = ed_flag_remove(cmd.flags, ED_FLG_UpdateSelection);
            cmd.cmd = ED_DelDeleteChar;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            // Pull back to insert mode.
            vim_change_state(vim_state, VIM_STATE_Insert);
          }
          else {
            vim_state->sub_cmd = VIM_SUBCMD_c;
          }
          break;
        case 'J':
          // TODO: multi-cursor.
          cmd.cmd = ED_SpecJoinLineBelow;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'r':
          vim_state->sub_cmd = VIM_SUBCMD_r;
          break;
          // Search.
        case '/':
          cmd.cmd = ED_FindRequestFind;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case '*':
          cmd.cmd = ED_FindRequestFindWithSeed;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
          // Yank/Paste.
        case 'y':
          if (prev_sub_cmd == VIM_SUBCMD_y) {
            cmd.cmd = ED_RequestClipboardCopy;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else {
            vim_state->sub_cmd = VIM_SUBCMD_y;
          }
          break;
        case 'p':
          cmd.cmd = ED_RequestClipboardPaste;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
        case 'P':
          cmd.cmd = ED_RequestClipboardPasteBeforeCursor;
          push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          break;
          // Visual mode engage!
        case 'v':
          vim_change_state(vim_state, VIM_STATE_Visual);
          if (!current_cursor_offset(scratch.arena, ctx, &cursor_offset))
          {
            String8 msg = str8_lit("Multiple cursors are not supported in VISUAL mode!");
            feed_queue_warning(msg);
            break;
          }
          vim_state->visual_line_mode_origin_offset = cursor_offset;
          break;
        case 'V':
          if (!current_cursor_offset(scratch.arena, ctx, &cursor_offset))
          {
            String8 msg = str8_lit("Multiple cursors are not supported in VISUAL LINE mode!");
            feed_queue_warning(msg);
            break;
          }

          vim_change_state(vim_state, VIM_STATE_Visual);
          vim_state->visual_line_mode = 1;
          vim_state->visual_line_mode_origin_offset = cursor_offset;

          break;
          // Closing.
        case 'Z':
          if (prev_sub_cmd == VIM_SUBCMD_Z) {
            cmd.cmd = ED_SaveRequestSave;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
            cmd.cmd = ED_CloseRequestClose;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          else {
            vim_state->sub_cmd = VIM_SUBCMD_Z;
          }
          break;
        case 'z':
          if (prev_sub_cmd == VIM_SUBCMD_z) {
            cmd.cmd = ED_NavCenterCameraCursor;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          } else {
            vim_state->sub_cmd = VIM_SUBCMD_z;
          }
          break;
        case 'Q':
          if (prev_sub_cmd == VIM_SUBCMD_Z) {
            cmd.cmd = ED_CloseRequestClose;
            push_vim_cmd_entry(scratch.arena, &cmd_lst, &cmd);
          }
          break;
        case 'f':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            vim_state->sub_cmd = VIM_SUBCMD_df;
          } else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_state->sub_cmd = VIM_SUBCMD_yf;
          }else {
            vim_state->sub_cmd = VIM_SUBCMD_f;
          }
          break;
        case 'F':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            vim_state->sub_cmd = VIM_SUBCMD_dF;
          } else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_state->sub_cmd = VIM_SUBCMD_yF;
          } else if (prev_sub_cmd == VIM_SUBCMD_c) {
            vim_state->sub_cmd = VIM_SUBCMD_cF;
          } else {
            vim_state->sub_cmd = VIM_SUBCMD_F;
          }
          break;
        case 't':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            vim_state->sub_cmd = VIM_SUBCMD_dt;
          } else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_state->sub_cmd = VIM_SUBCMD_yt;
          }else {
            vim_state->sub_cmd = VIM_SUBCMD_t;
          }
          break;
        case 'T':
          if (prev_sub_cmd == VIM_SUBCMD_d) {
            vim_state->sub_cmd = VIM_SUBCMD_dT;
          } else if (prev_sub_cmd == VIM_SUBCMD_y) {
            vim_state->sub_cmd = VIM_SUBCMD_yT;
          } else if (prev_sub_cmd == VIM_SUBCMD_c) {
            vim_state->sub_cmd = VIM_SUBCMD_cT;
          } else {
            vim_state->sub_cmd = VIM_SUBCMD_T;
          }
          break;
      }
      break;
  }

  flush_vim_cmd_list(ctx, vim_state, &cmd_lst);
  // Keep repeats active if we're processing a subcommand or we processed a repeat.
  vim_state->repeat = vim_state->repeat *
      (captured_repeat || vim_state->sub_cmd != VIM_SUBCMD_None);

  scratch_end(scratch);
}

void vim_insert_indent_line(EditorCtx* ctx, uint32_t command) {
  Temp scratch = scratch_begin(NULL);
  EditorCursorArray cursors = {0};
  ed_cursor_ranges(scratch.arena, ctx, &cursors);
  if (cursors.size != 1) {
    scratch_end(scratch);
    return;
  }

  uint64_t cursor_offset = cursors.array[0].cursor_off;
  uint64_t line = ed_line_at_offset(ctx, cursor_offset);
  EditorOffsetRange line_range = {0};
  ed_byte_range_at_line(ctx, line, &line_range);
  uint64_t* offsets = push_array(scratch.arena, uint64_t, 2);
  offsets[0] = line_range.first_off;
  offsets[1] = cursor_offset;
  EditorCmd cmd = {0};
  cmd.cmd = ED_SelectionClearSelections;
  ed_push_command(ctx, &cmd);
  cmd.cmd = ED_NavMoveCursorTo;
  cmd.byte_offsets.array = &offsets[0];
  cmd.byte_offsets.size = 1;
  ed_push_command(ctx, &cmd);
  cmd.cmd = ED_NavMoveCursorTo;
  cmd.flags = ED_FLG_UpdateSelection;
  cmd.byte_offsets.array = &offsets[1];
  cmd.byte_offsets.size = 1;
  ed_push_command(ctx, &cmd);
  cmd.cmd = command;
  cmd.flags = 0;
  cmd.byte_offsets.array = 0;
  cmd.byte_offsets.size = 0;
  ed_push_command(ctx, &cmd);
  cmd.cmd = ED_SelectionClearSelections;
  ed_push_command(ctx, &cmd);
  scratch_end(scratch);
}

void vim_insert_ctrl_u(EditorCtx* ctx, VimProcessorState* vim_state) {
  Temp scratch = scratch_begin(NULL);
  EditorCursorArray cursors = {0};
  ed_cursor_ranges(scratch.arena, ctx, &cursors);
  if (cursors.size != 1) {
    scratch_end(scratch);
    return;
  }

  uint64_t cursor_offset = cursors.array[0].cursor_off;
  uint64_t line = ed_line_at_offset(ctx, cursor_offset);
  EditorOffsetRange line_range = {0};
  ed_byte_range_at_line(ctx, line, &line_range);
  if (cursor_offset == line_range.first_off && line > 1) {
    EditorOffsetRange previous_line_range = {0};
    ed_byte_range_at_line(ctx, line - 1, &previous_line_range);
    uint64_t* offsets = push_array(scratch.arena, uint64_t, 2);
    offsets[0] = previous_line_range.last_off;
    offsets[1] = line_range.first_off;
    if (offsets[0] < offsets[1]) {
      EditorCmd cmd = {0};
      cmd.cmd = ED_SelectionClearSelections;
      ed_push_command(ctx, &cmd);
      cmd.cmd = ED_NavMoveCursorTo;
      cmd.byte_offsets.array = &offsets[0];
      cmd.byte_offsets.size = 1;
      ed_push_command(ctx, &cmd);
      cmd.cmd = ED_NavMoveCursorTo;
      cmd.flags = ED_FLG_UpdateSelection;
      cmd.byte_offsets.array = &offsets[1];
      cmd.byte_offsets.size = 1;
      ed_push_command(ctx, &cmd);
      cmd.cmd = ED_DelDeleteChar;
      cmd.flags = 0;
      cmd.byte_offsets.array = 0;
      cmd.byte_offsets.size = 0;
      ed_push_command(ctx, &cmd);
      vim_state->insert_session_start_offset = offsets[0];
      vim_state->insert_session_start_valid = 1;
    }
    scratch_end(scratch);
    return;
  }

  uint64_t start_offset = line_range.first_off;
  if (vim_state->insert_session_start_valid &&
      vim_state->insert_session_start_offset >= line_range.first_off &&
      vim_state->insert_session_start_offset < cursor_offset) {
    start_offset = vim_state->insert_session_start_offset;
  }
  if (start_offset < cursor_offset) {
    uint64_t* offsets = push_array(scratch.arena, uint64_t, 2);
    offsets[0] = start_offset;
    offsets[1] = cursor_offset;
    EditorCmd cmd = {0};
    cmd.cmd = ED_SelectionClearSelections;
    ed_push_command(ctx, &cmd);
    cmd.cmd = ED_NavMoveCursorTo;
    cmd.byte_offsets.array = &offsets[0];
    cmd.byte_offsets.size = 1;
    ed_push_command(ctx, &cmd);
    cmd.cmd = ED_NavMoveCursorTo;
    cmd.flags = ED_FLG_UpdateSelection;
    cmd.byte_offsets.array = &offsets[1];
    cmd.byte_offsets.size = 1;
    ed_push_command(ctx, &cmd);
    cmd.cmd = ED_DelDeleteChar;
    cmd.flags = 0;
    cmd.byte_offsets.array = 0;
    cmd.byte_offsets.size = 0;
    ed_push_command(ctx, &cmd);
    vim_state->insert_session_start_offset = start_offset;
    vim_state->insert_session_start_valid = 1;
  }
  scratch_end(scratch);
}

void vim_process(EditorCtx* ctx, UIState* state, VimProcessorState* vim_state, char c) {
  VimState previous_state = vim_state->state;
  EditorCmd cmd = {0};
  uint32_t processed = 0;
  if (mod_active(OS_KEY_MOD_Ctrl)) {
    if (vim_insert_like(vim_state)) {
      switch (c) {
      case 'd':
      case 't':
      case 'u':
        processed = 1;
        break;
      }
    } else if (vim_state->state == VIM_STATE_Visual) {
      switch (c) {
      case 'd':
        cmd.cmd = ED_NavPageDown;
        cmd.flags |= ED_FLG_UpdateSelection;
        ed_push_command(ctx, &cmd);
        processed = 1;
        break;
      case 'u':
        cmd.cmd = ED_NavPageUp;
        cmd.flags |= ED_FLG_UpdateSelection;
        ed_push_command(ctx, &cmd);
        processed = 1;
        break;
      }
    }
    else if (vim_state->state == VIM_STATE_Command) {
      switch (c) {
      case 'd':
        cmd.cmd = ED_NavPageDown;
        ed_push_command(ctx, &cmd);
        processed = 1;
        break;
      case 'u':
        cmd.cmd = ED_NavPageUp;
        ed_push_command(ctx, &cmd);
        processed = 1;
        break;
      case 'j':
        if (mod_active(OS_KEY_MOD_Alt)) {
          cmd.cmd = ED_MCDupCursorDown;
          ed_push_command(ctx, &cmd);
          processed = 1;
        }
        break;
      case 'k':
        if (mod_active(OS_KEY_MOD_Alt)) {
          cmd.cmd = ED_MCDupCursorUp;
          ed_push_command(ctx, &cmd);
          processed = 1;
        }
        break;
      }
    }
  }

  if (!processed) {
    switch (vim_state->state) {
    case VIM_STATE_Insert:
      cmd.cmd = ED_InsInsert;
      cmd.buf = str8(&c, 1);
      ed_push_command(ctx, &cmd);
      break;
    case VIM_STATE_Replace:
      cmd.cmd = ED_InsOverwriteInsertBuf;
      cmd.buf = str8(&c, 1);
      ed_push_command(ctx, &cmd);
      break;
    case VIM_STATE_Visual:
      vim_process_vis(ctx, vim_state, c);
      break;
    default:
      vim_process_cmd(ctx, vim_state, c);
      break;
    }
  }

  if ((previous_state != VIM_STATE_Insert && previous_state != VIM_STATE_Replace) &&
      vim_insert_like(vim_state)) {
    Temp scratch = scratch_begin(NULL);
    uint64_t cursor_offset = 0;
    if (current_cursor_offset(scratch.arena, ctx, &cursor_offset)) {
      vim_state->insert_session_start_offset = cursor_offset;
      vim_state->insert_session_start_valid = 1;
    } else {
      vim_state->insert_session_start_valid = 0;
    }
    scratch_end(scratch);
  }

  if (vim_state->state == VIM_STATE_Visual && vim_state->visual_line_mode) {
    vim_visual_line_mode_update_selection(ctx, vim_state);
  }
}

// Primary hooks to engage vim behavior.
DEF_PLUGIN_EDITOR_INPUT_HOOK() {
  // Pull our data.
  EditorData data = {0};
  ed_fetch_persistent_data(ctx, &data);
  VimProcessorState* vim_state = *data.data;
  EditorCmd cmd = {0};

  String8 txt = os_text_event();
  os_eat_text_event();
  for EachIndex(i, txt.size) {
    vim_process(ctx, state, vim_state, txt.str[i]);
  }

  if (key_match(OS_KEY_Esc)) {
    vim_esc(ctx, vim_state);
  }

  if (vim_insert_like(vim_state)) {
    if (key_match(OS_KEY_D, .mods = OS_KEY_MOD_Ctrl)) {
      vim_insert_indent_line(ctx, ED_SpecUntab);
    }
    if (key_match(OS_KEY_T, .mods = OS_KEY_MOD_Ctrl)) {
      vim_insert_indent_line(ctx, ED_SpecTab);
    }
    if (key_match(OS_KEY_U, .mods = OS_KEY_MOD_Ctrl)) {
        vim_insert_ctrl_u(ctx, vim_state);
    }
  }

  uint32_t nav_cmd = 0;
  if (key_match(OS_KEY_Left)) {
    nav_cmd = ED_NavLeft;
  } else if (key_match(OS_KEY_Right)) {
    nav_cmd = ED_NavRight;
  } else if (key_match(OS_KEY_Up)) {
    nav_cmd = ED_NavLineUp;
  } else if (key_match(OS_KEY_Down)) {
    nav_cmd = ED_NavLineDown;
  } else if (key_match(OS_KEY_Home)) {
    nav_cmd = ED_NavBeginningOfLine;
  } else if (key_match(OS_KEY_End)) {
    nav_cmd = ED_NavEndOfLine;
  } else if (key_match(OS_KEY_PageUp)) {
    nav_cmd = ED_NavPageUp;
  } else if (key_match(OS_KEY_PageDown)) {
    nav_cmd = ED_NavPageDown;
  }

  if (nav_cmd != 0) {
    cmd.cmd = nav_cmd;
    if (vim_state->state == VIM_STATE_Visual) {
      cmd.flags |= ED_FLG_UpdateSelection;
    }
    ed_push_command(ctx, &cmd);
    if (vim_state->state == VIM_STATE_Visual && vim_state->visual_line_mode) {
      vim_visual_line_mode_update_selection(ctx, vim_state);
    }
  }

  if (key_match(OS_KEY_Backspace)) {
    if (vim_insert_like(vim_state)) {
      cmd.cmd = ED_DelBackspaceChar;
      ed_push_command(ctx, &cmd);
    }
  }

  if (key_match(OS_KEY_Delete)) {
    if (vim_insert_like(vim_state)) {
      cmd.cmd = ED_DelDeleteChar;
      ed_push_command(ctx, &cmd);
    }
  }

  if (key_match(OS_KEY_Return)) {
    if (vim_insert_like(vim_state)) {
      cmd.cmd = ED_InsNewline;
      ed_push_command(ctx, &cmd);
    }
  }

  // Now we can populate the tray info.
  // We will show the following:
  // VIM (INS/REPLACE/VISUAL) (repeat #) (subcmd)
  Temp scratch = scratch_begin(NULL);
  EditorTextRun run = {0};
  EditorEquippedText etxt = {0};
  uint32_t idx = 0;

  run.size += 1; // VIM.
  if (vim_state->state != VIM_STATE_Command) {
    run.size += 1;
  }

  if (vim_state->repeat != 0) {
    run.size += 1;
  }

  if (vim_state->sub_cmd != VIM_SUBCMD_None) {
    run.size += 1;
  }

  run.array = push_array(scratch.arena, EditorEquippedText, run.size);

  // VIM.
  etxt.text = str8_lit("VIM");
  etxt.color = vim_state->default_color;
  run.array[idx++] = etxt;

  // (INSERT/REPLACE/VISUAL).
  etxt.text = str8_lit("");
  switch (vim_state->state) {
  case VIM_STATE_Command:
    break;
  case VIM_STATE_Insert:
    etxt.text = str8_lit(" INSERT");
    etxt.color = vim_state->ins_color;
    break;
  case VIM_STATE_Replace:
    etxt.text = str8_lit(" REPLACE");
    etxt.color = vim_state->repl_color;
    break;
  case VIM_STATE_Visual:
    if (vim_state->visual_line_mode != 0) {
      etxt.text = str8_lit(" VISUAL LINE");
    } else {
      etxt.text = str8_lit(" VISUAL");
    }
    etxt.color = vim_state->vis_color;
    break;
  }

  if (etxt.text.size != 0) {
    run.array[idx++] = etxt;
  }

  // (repeat #).
  if (vim_state->repeat != 0) {
    etxt.text = str8_fmt(scratch.arena, " (%u)", vim_state->repeat);
    etxt.color = vim_state->default_color;
    run.array[idx++] = etxt;
  }

  // (subcmd).
  if (vim_state->sub_cmd != VIM_SUBCMD_None) {
    etxt.text = str8_fmt(scratch.arena, " (%c)", vim_state->sub_cmd);
    etxt.color = vim_state->default_color;
    run.array[idx++] = etxt;
  }
  ed_populate_user_defined_tray_text(ctx, &run, 0);

  // Add cursor style.
  EditorCursorStyle style = {0};
  if (vim_insert_like(vim_state)) {
    style.color = vim_state->ins_cursor_color;
  }
  else {
    style.color = vim_state->cmd_cursor_color;
    style.flags = ED_CURSOR_FLG_Embolden;
  }
  ed_apply_cursor_style(ctx, &style);
  scratch_end(scratch);
}

DEF_PLUGIN_EDITOR_INIT_HOOK() {
  EditorData data = {0};
  if (from_recompile) {
    ed_fetch_persistent_data(ctx, &data);
    VimProcessorState* vim_state = *data.data;
    // If the state has not been created, create it now.
    if (vim_state == NULL) {
      vim_state = push_array(data.arena, VimProcessorState, 1);
      *data.data = vim_state;
    }
    vim_populate_colors(ctx, vim_state);
  }
  else {
    // Create the vim processor state.
    ed_new_persistent_data(ctx, &data);
    VimProcessorState* vim_state = push_array(data.arena, VimProcessorState, 1);
    *data.data = vim_state;
    vim_populate_colors(ctx, vim_state);
  }
}
