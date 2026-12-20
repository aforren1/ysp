function test_mex_vis()
%TEST_MEX_VIS  ysp-vis in MATLAB or Octave, on the simulated display (no
%   window, no GPU): the core ysp_vis and the thin ysp_screen, ysp_gfx and
%   ysp_video. Checks the frame loop and its records in seconds and int64
%   ns, the options and their refusals, the order errors, aborts, events,
%   window calls without a window, the phase A draw path on gfx's null
%   backend, the shared tables of ysp_audio and ysp_timeline, and the
%   lifetime rule: one handle table for the three MEX files, and a clear of
%   one MEX file leaves the others' objects open until the last one goes.
%   Build first (build.m: ysp_audio, ysp_timeline, ysp_vis, ysp_screen,
%   ysp_gfx, ysp_video). Windows and macOS. Prints PASS with the number of checks.

    global YSP_VIS_CHECKS %#ok<GVMIS>
    YSP_VIS_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    clear ysp_screen ysp_gfx ysp_video;
    P = 0.004;                         % a fast simulated display keeps the test short
    sim = {'backend', 'sim', 'sim_period', P};

    % ---- versions and the core
    [bv, hv] = ysp_screen('version');
    check(strcmp(bv, '2.1.0') && ~isempty(regexp(hv, '^\d+\.\d+\.\d+$', 'once')), 'version: binding %s, header %s', bv, hv);
    [~, gv] = ysp_gfx('version');
    [~, vv] = ysp_video('version');
    info = ysp_vis('info');
    check(info.users == 3 && strcmp(info.screen_h, hv) && strcmp(info.gfx_h, gv) && strcmp(info.video_h, vv), ...
          'the core: three thin files attached, the headers'' versions');
    is_linux = isunix && ~ismac;
    sdl = '3.4.0';
    if is_linux, sdl = '3.4.18'; end   % X11 needs 3.4.18 (tools/vendor_vis.py)
    check(strcmp(info.sdl, sdl), 'static SDL3 %s (got %s)', sdl, info.sdl);
    dll = '.dll';
    if ismac, dll = '.dylib'; end
    if is_linux
        % no ANGLE: GLX_OML uses the system's libGL
        check(isempty(dir(fullfile(info.module_dir, 'libEGL*'))), 'no ANGLE beside the core on Linux: %s', info.module_dir);
    else
        check(exist(fullfile(info.module_dir, ['libEGL' dll]), 'file') == 2 && ...
              exist(fullfile(info.module_dir, ['libGLESv2' dll]), 'file') == 2, 'ANGLE beside the core: %s', info.module_dir);
    end
    check(strcmp(info.module_dir, here), 'the core''s directory is this one: %s', info.module_dir);
    check(exist(fullfile(here, 'SDL3.dll'), 'file') ~= 2 && isempty(dir(fullfile(here, 'libSDL3*'))), ...
          'no SDL3 library beside the MEX files (linked statically)');
    o = ysp_screen('options');
    check(isfield(o, 'windowed') && isfield(o, 'backend') && isfield(o, 'settle') && isfield(o, 'window_thread'), 'options');
    % 'constants': the sets of the numeric records and events only (2.0.0)
    c = ysp_screen('constants');
    check(c.Tier.SIM == 4 && c.Path.SIMULATED == 4 && c.EventType.PRESS == 1 && c.Kind.KEYBOARD == 0 && ...
          c.FlipFlag.LATE_TARGET == 4 && c.Phase.EXTENSION == 6 && c.PANIC_EXIT_CODE == 99, 'constants: the sets');
    check(~isfield(c, 'TIER_SIM') && ~isfield(c, 'ABORT_PANIC') && ~isfield(c, 'SETTLED') && ~isfield(c, 'AbortReason') && ...
          ~isfield(c, 'Backend'), 'constants: no flat names, no set that comes as a name');

    % ---- the shared tables (ysp_audio and ysp_timeline beside this directory)
    s = ysp_video('shared');
    [~, ahv] = ysp_audio('version');
    [~, thv] = ysp_timeline('version');
    check(s.abi == 1 && strcmp(s.audio, ahv) && strcmp(s.timeline, thv) && s.channels == 1024, ...
          'shared: the owners'' tables (audio %s, timeline %s)', s.audio, s.timeline);

    % ---- refusals
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'nope'));
    % an enum is its name only: a number is refused (2.0.0)
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 5));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'settle', 3));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'patch_corner', 1));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'min_tier', 2));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'min_tier', 'tier_2'));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'no_such_option', 1));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'sim_period', -1));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'sim_period', NaN));
    expect_error('ysp_screen:arg', @() ysp_screen('open', 'backend', 'sim', 'size', [800 600 3]));
    expect_error('ysp_screen:open', @() ysp_screen('open', 'backend', 'sim', 'lead', 2));
    expect_error('ysp_screen:handle', @() ysp_screen('begin', uint64(7)));
    expect_error('ysp_screen:usage', @() ysp_screen('nope'));

    % ---- the frame loop
    h = ysp_screen('open', sim{:}, 'settle', 'OFF', 'min_tier', 't3');   % names in any case
    check(isa(h, 'uint64') && h > bitshift(uint64(1), 32), 'open: a uint64 handle of this module');
    caps = ysp_screen('caps', h);
    check(strcmp(caps.backend, 'sim') && caps.period_ns == int64(4000000), 'caps: sim, period');
    check(strcmp(caps.kind, 'fixed_grid') && strcmp(caps.worst_tier, 'unknown'), 'caps: kind and worst tier as names');
    check(caps.margin_ns == int64(0) && caps.margin == 0 && ~caps.os_input_stamps, ...
          'caps: margin 0 (the core''s), no OS input stamps (METAL only)');
    check(~isempty(strfind(ysp_screen('describe', h), 'sim')), 'describe');
    on = zeros(1, 30);
    for i = 1:30
        f = ysp_screen('begin', h);
        on(i) = double(f.onset_ns);
        if i == 1, f1 = f; end
        check(f.index == i - 1 && f.period_ns == int64(4000000) && isa(f.onset_ns, 'int64'), 'frame %d', i - 1);
        ysp_screen('flip', h);
    end
    check(all(diff(on) > 0), 'onsets rise');
    r = ysp_screen('wait_flip', h);
    check(r.index == 29, 'wait_flip: the newest record');
    recs = ysp_screen('records', h);
    check(numel(recs) == 30 && isequal([recs.index], 0:29), 'records: every flip, oldest first');
    check(all([recs.path] == c.Path.SIMULATED) && all([recs.tier] == c.Tier.SIM), 'records: path and tier, numbers');
    check(all(arrayfun(@(x) x.residual_ns == x.onset_ns - x.target_ns && x.onset == double(x.onset_ns) / 1e9, recs)), ...
          'records: seconds and exact ns');
    check(recs(1).target_ns == f1.onset_ns, 'flip targets the predicted onset');
    check(numel(recs(1).phases) == 7 && isnan(recs(1).phases(6)) && recs(1).phases(7) == 0, 'phases: GPU unknown, no extension');
    check(isempty(ysp_screen('records', h)), 'records drains');

    f = ysp_screen('begin', h);
    ysp_screen('flip_at', h, f.onset + 3 * f.period);
    r = ysp_screen('wait_flip', h);
    check(r.target_ns == f.onset_ns + int64(3 * 4000000) && ~r.late && abs(r.residual) < 1e-6, 'flip_at: three frames on');
    f = ysp_screen('begin', h);
    ysp_screen('flip_at', h, f.onset - 10 * f.period);
    r = ysp_screen('wait_flip', h);
    check(r.late && bitand(r.flags, c.FlipFlag.LATE_TARGET) ~= 0, 'flip_at in the past: a late target');
    expect_error('ysp_screen:order', @() ysp_screen('flip', h));
    ysp_screen('begin', h);
    expect_error('ysp_screen:order', @() ysp_screen('begin', h));
    expect_error('ysp_screen:arg', @() ysp_screen('flip_at', h, -1));
    expect_error('ysp_screen:arg', @() ysp_screen('mark', h, 'swap'));
    expect_error('ysp_screen:arg', @() ysp_screen('mark', h, 0));
    ysp_screen('mark', h, 'evaluate');
    ysp_screen('flip', h);
    r = ysp_screen('wait_flip', h);
    check(~isnan(r.phases(1)), 'mark: the evaluate phase');
    ysp_screen('begin', h);
    t0 = tic;
    while toc(t0) < 0.002, end
    ysp_screen('mark', h, 'extension');
    ysp_screen('flip', h);
    r = ysp_screen('wait_flip', h);
    check(r.phases(7) >= 0.002 && r.phases(2) == 0, 'mark: the extension phase (1.5.0)');

    % ---- aborts
    ysp_screen('request_abort');
    [f, quit] = ysp_screen('begin', h);
    check(isempty(f) && iscell(quit.reasons) && any(strcmp(quit.reasons, 'request')) && ~quit.panic && isa(quit.t_ns, 'int64'), ...
          'request_abort: [f, quit] returns it');
    ysp_screen('request_abort');
    expect_error('ysp_screen:abort', @() ysp_screen('begin', h));
    [f, quit] = ysp_screen('begin', h);
    check(~isempty(f) && isempty(quit), 'the next begin starts a frame');
    ysp_screen('flip', h);

    % ---- events and window calls without a window
    e = ysp_screen('poll', h);
    check(isstruct(e) && isempty(e) && isfield(e, 't_ns') && isfield(e, 'ticks'), 'poll: the shared event layout, none');
    expect_error('ysp_screen:not_implemented', @() ysp_screen('title', h, 'block 2'));
    expect_error('ysp_screen:not_implemented', @() ysp_screen('cursor', h, true));
    expect_error('ysp_screen:not_implemented', @() ysp_screen('grab', h, false));
    st = ysp_screen('settle', h);
    check(strcmp(st.result, 'skipped') && strcmp(st.mode, 'off'), 'settle: skipped on sim, the names');
    sy = ysp_screen('sync', h);
    check(~sy.untimed && ischar(sy.rule) && isempty(sy.rule), 'sync: no rule fired, an empty name');

    % ---- the display: by name and bounds in a list (2.1.0, ysp/screen.h 0.23.0); none on sim
    d = ysp_screen('display', h);
    check(isstruct(d) && isempty(d) && isfield(d, 'x_display') && isfield(d, 'name'), 'display: none on sim (a 1 x 0 struct)');
    L = struct('id', {1, 2, 3}, 'name', {'DELL U2412M', 'DELL U2412M', 'LG 27GN950'}, 'x', {0, 1920, -2560}, ...
               'y', {0, 0, 0}, 'w', {1920, 1920, 2560}, 'h', {1200, 1200, 1440}, 'primary', {true, false, false}, ...
               'x_display', {'', '', ''});
    d = ysp_screen('find_display', 'LG 27GN950', [], L);
    check(d.id == 3 && d.x == -2560, 'find_display: by name');
    d = ysp_screen('find_display', '', [1920 0 1920 1200], L);
    check(d.id == 2 && strcmp(d.name, 'DELL U2412M'), 'find_display: by bounds');
    d = ysp_screen('find_display', 'DELL U2412M', [0 0 1920 1200], L);
    check(d.id == 1 && d.primary && isequal(fieldnames(d), fieldnames(L)), 'find_display: name and bounds, the list''s row');
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'DELL U2412M', [], L));            % two
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'LG 27GN950', [0 0 2560 1440], L));  % a near match
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', '', [], L));                       % neither field
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'x', [], struct([])));              % no display
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'x', [0 0 1], L));
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'x', [0 0 0.5 1], L));
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'x', [], struct('name', 'x')));    % no bounds
    expect_error('ysp_screen:usage', @() ysp_screen('find_display', 'x'));
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'x', [0 0; 1920 1200], L));   % 1x4 only
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'x', [0; 0; 1920; 1200], L));
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', ['DELL U2412M' char(0) 'x'], [], L));   % C would cut it
    B = L;
    B(2).name = ['DELL U2412M' char(0) 'x'];
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'LG 27GN950', [], B));
    B = L;
    B(2).id = 1.5;
    expect_error('ysp_screen:arg', @() ysp_screen('find_display', 'LG 27GN950', [], B));
    % the message lists every display, past 1024 bytes
    W = struct('id', num2cell(1:40), 'name', arrayfun(@(k) sprintf('%s %02d', repmat('M', 1, 50), k), 1:40, 'UniformOutput', false), ...
               'x', num2cell(1920 * (0:39)), 'y', 0, 'w', 1920, 'h', 1080, 'primary', false, 'x_display', '');
    m = '';
    try
        ysp_screen('find_display', 'nothing', [], W);
    catch e
        m = e.message;
    end
    check(numel(m) > 2400 && ~isempty(strfind(m, [repmat('M', 1, 50) ' 40'' at 74880,0'])), ...
          'find_display: a long message whole (%d bytes)', numel(m)); %#ok<STREMP>
    m = '';
    try
        ysp_screen('find_display', 'LG 27GN950', [0 0 2560 1440], L);
    catch e
        m = e.message;
    end
    check(~isempty(strfind(m, 'no display is named ''LG 27GN950'' at 0,0 2560x1440')) && ...
          ~isempty(strfind(m, '''DELL U2412M'' at 0,0 1920x1200 (primary);')), 'find_display: the message lists the displays'); %#ok<STREMP>
    % two X screens, one monitor each, both at 0,0: x_display tells them apart in the message
    X = struct('id', {5, 6}, 'name', 'P2419H', 'x', 0, 'y', 0, 'w', 1920, 'h', 1080, 'primary', false, ...
               'x_display', {':0.0', ':0.1'});
    m = '';
    try
        ysp_screen('find_display', '', [0 0 1920 1080], X);
    catch e
        m = e.message;
    end
    check(~isempty(strfind(m, 'on :0.0;')) && ~isempty(strfind(m, 'on :0.1;')), 'find_display: x_display in the message'); %#ok<STREMP>

    % ---- gfx on a screen handle from ysp_screen: one table
    g = ysp_gfx('open', h, 0.5);
    check(isa(g, 'uint64') && g ~= h, 'ysp_gfx opens on ysp_screen''s handle');
    expect_error('ysp_gfx:handle', @() ysp_gfx('begin', h));      % a screen handle is not a gfx
    expect_error('ysp_screen:handle', @() ysp_screen('begin', g));
    expect_error('ysp_gfx:order', @() ysp_gfx('begin', g));       % before the screen's begin
    expect_error('ysp_gfx:refused', @() ysp_gfx('open', h));      % one per screen
    for i = 1:3
        ysp_screen('begin', h);
        ysp_gfx('begin', g);
        ysp_gfx('rect', g, [0 0 100 50], [1 0 0]);
        ysp_gfx('rect', g, [10 10 5 5], 0.25);
        if i == 1, expect_error('ysp_screen:order', @() ysp_screen('flip', h)); end
        ysp_gfx('end', g);
        ysp_screen('flip', h);
    end
    check(true, 'gfx: three frames on the null backend');

    % ---- lifetime: a clear of one MEX file leaves the others' objects
    clear ysp_gfx;
    info = ysp_vis('info');
    check(info.users == 2 && info.screens == 1 && info.gfx == 1, 'clear ysp_gfx: the screen and the gfx stay');
    ysp_screen('begin', h);
    ysp_gfx('begin', g);               % ysp_gfx loads again and finds its handle
    ysp_gfx('end', g);
    ysp_screen('flip', h);
    info = ysp_vis('info');
    check(info.users == 3, 'ysp_gfx attached again');
    clear ysp_screen;
    info = ysp_vis('info');
    check(info.users == 2 && info.screens == 1, 'clear ysp_screen: the screen stays for ysp_gfx');
    expect_error('ysp_gfx:order', @() ysp_gfx('begin', g));
    f = ysp_screen('begin', h);        % ysp_screen loads again: the same handle
    ysp_gfx('begin', g);
    ysp_gfx('end', g);
    ysp_screen('flip', h);
    check(~isempty(f), 'the old screen handle works after ysp_screen loads again');

    % ---- close: the gfx goes with its screen; the rest of the records come back
    rest = ysp_screen('close', h);
    check(isstruct(rest) && numel(rest) >= 1, 'close returns the records not read yet (%d)', numel(rest));
    expect_error('ysp_gfx:handle', @() ysp_gfx('begin', g));
    expect_error('ysp_screen:handle', @() ysp_screen('begin', h));
    info = ysp_vis('info');
    check(info.screens == 0 && info.gfx == 0, 'nothing open');

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX
    [cmds, ent] = sig_entry(here, 'ysp_screen');
    u = unique(cmds);
    check(numel(u) == 29, 'signatures: %d commands', numel(u));
    % request_abort would abort the next begin; displays and modes ask the OS
    check(sig_commands_ok(@ysp_screen, u, {'request_abort', 'displays', 'modes'}) == numel(u), ...
          'signatures: every command is one');
    hs = ysp_screen('open', sim{:});
    ph = refused(@() ysp_screen('mark', hs, 'zz'));
    check(isequal(sig_choices(ent, 'phase'), ph(~strcmp(ph, 'swap') & ~strcmp(ph, 'gpu'))), 'signatures: mark phases');
    ysp_screen('close', hs);
    check(isequal(sig_choices(ent, 'backend'), refused(@() ysp_screen('open', 'backend', 'zz'))), 'signatures: backend');
    check(isequal(sig_choices(ent, 'min_tier'), refused(@() ysp_screen('open', 'min_tier', 'zz'))), 'signatures: min_tier');
    check(isequal(sig_choices(ent, 'settle'), refused(@() ysp_screen('open', 'settle', 'zz'))), 'signatures: settle');

    % ---- the last clear closes what is still open
    h2 = ysp_screen('open', sim{:});
    g2 = ysp_gfx('open', h2);   %#ok<NASGU>
    clear ysp_screen ysp_gfx ysp_video;
    info = ysp_vis('info');
    check(info.users == 0 && info.screens == 0 && info.gfx == 0, 'the last thin file gone: every object closed');
    expect_error('ysp_screen:handle', @() ysp_screen('begin', h2));
    clear ysp_screen ysp_gfx ysp_video ysp_vis;

    fprintf('PASS test_mex_vis (%d checks)\n', YSP_VIS_CHECKS);
end

function check(cond, msg, varargin)
    global YSP_VIS_CHECKS %#ok<GVMIS>
    YSP_VIS_CHECKS = YSP_VIS_CHECKS + 1;
    if ~cond
        error('test_mex_vis:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_VIS_CHECKS %#ok<GVMIS>
    YSP_VIS_CHECKS = YSP_VIS_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_vis:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_vis:fail', 'FAIL: expected %s, nothing was raised', id);
end

function [cmds, ent] = sig_entry(here, fn)
    % the commands of fn's entry in functionSignatures.json, and the entry's text
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, ['"' fn '": {']);
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
end

function c = sig_choices(ent, name)
    % the choices of the first argument called name in an entry
    t = regexp(ent, ['"name": "' name '",\s*"kind": "\w+",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"'], 'tokens', 'once');
    c = choices(t{1});
end

function c = refused(f)
    % the names a MEX refusal lists after "one of"
    c = {};
    try
        f();
    catch e
        c = choices(e.message(strfind(e.message, 'one of'):end));
    end
end

function n = sig_commands_ok(f, cmds, skip)
    % calls each command with a handle of nothing; counts those that are not "unknown command"
    n = 0;
    for i = 1:numel(cmds)
        if any(strcmp(cmds{i}, skip)), n = n + 1; continue; end
        try
            f(cmds{i}, uint64(0));
            n = n + 1;
        catch e
            if isempty(strfind(e.message, 'unknown command')), n = n + 1; end %#ok<STREMP>
        end
    end
end

function c = choices(list)
    % "'a','b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_]+)''', 'tokens'), 'UniformOutput', false);
end

function ent = entry(txt, k)
    % the text of the JSON object that starts at the first brace after k
    b = k - 1 + strfind(txt(k:end), '{');
    b = b(1);
    depth = 0;
    for i = b:numel(txt)
        if txt(i) == '{', depth = depth + 1; elseif txt(i) == '}', depth = depth - 1; end
        if depth == 0, break; end
    end
    ent = txt(b:i);
end
