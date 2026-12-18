function test_mex_parallel()
%TEST_MEX_PARALLEL  Checks of the ysp_parallel MEX function. Runs in MATLAB
%   and in Octave. Prints PASS, or stops with the error of the first check
%   that failed.
%
%   Build first (run build.m), then from this directory:  test_mex_parallel
%
%   No port is needed: the times and names are checked before the open, and
%   where the system lists no port, an empty 'open' fails with
%   ysp_parallel:open and says what to check (ysp/parallel.h 0.6.0). A test
%   does not open a real port unless asked: with YSP_PARALLEL_TEST_PORT=1 in
%   the environment, an empty 'open' takes the only port listed, and the
%   registers' names, the pulse widths and 'info' are checked on it (it
%   writes to the port). ysp_parallel is not built on macOS.

    here = fileparts(mfilename('fullpath'));
    addpath(here);
    global YSP_PARALLEL_CHECKS %#ok<GVMIS>
    YSP_PARALLEL_CHECKS = 0;
    if exist('ysp_parallel', 'file') ~= 3
        fprintf('ysp_parallel: not built on this platform, skipped\n');
        return;
    end

    [v, hv] = ysp_parallel('version');
    check(strcmp(v, '2.1.0') && ischar(hv) && ~isempty(hv), 'ysp_parallel version %s', v);
    % Times are seconds.
    t0 = ysp_parallel('now');
    pause(0.05);
    t1 = ysp_parallel('now');
    check(t1 - t0 > 0.04 && t1 - t0 < 1, 'ysp_parallel(''now'') is not in seconds: %g', t1 - t0);
    expect_error('ysp_parallel:usage', @() ysp_parallel('now_us'));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('runtime', -1e-3)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('deadline', Inf)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('period', NaN)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('period', 1e10)));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', struct('runtime_ns', 5e5)));
    expect_error('ysp_parallel:handle', @() ysp_parallel('status', uint64(2^40)));
    expect_error('ysp_parallel:handle', @() ysp_parallel('info', uint64(2^40)));

    % ---- names only (docs/bindings.md, "One way: enums") ----
    lst = ysp_parallel('list');
    for i = 1:numel(lst)
        check(any(strcmp(lst(i).backend, {'ppdev', 'direct', 'inpout'})), 'list: backend %s', lst(i).backend);
    end
    % A backend is a name in any case; a number, an unknown name and a bare
    % device path are refused before the open.
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', 2));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', 'drect', 888));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', '/dev/parport1'));
    expect_error('ysp_parallel:arg', @() ysp_parallel('open', 'direct', 70000));
    expect_error('ysp_parallel:usage', @() ysp_parallel('open', 'direct', 888, 1));
    msg = error_message(@() ysp_parallel('open', 'drect'));
    check(isequal(listed(msg), {'default', 'ppdev', 'direct', 'inpout'}), 'backend names in the refusal: %s', msg);
    inpout = false;
    if ispc
        sys32 = fullfile(getenv('SystemRoot'), 'System32');
        inpout = exist(fullfile(sys32, 'inpoutx64.dll'), 'file') || exist(fullfile(sys32, 'inpout32.dll'), 'file');
    end
    if ~ispc
        open_or_fail(@() ysp_parallel('open', 'PPDEV', '/dev/ysp-test-no-such-parport'));
    elseif ~inpout   % with InpOut, base 1 would write to I/O port 3
        open_or_fail(@() ysp_parallel('open', 'INPOUT', 1));
    end
    % ysp/parallel.h v0.5.0: the form the backend does not read is refused
    % before the device, with the form to use; it used to open the default
    % port. With the rule broken these would open a real port, so they run
    % only where none can open: no InpOut DLL (Windows), no port listed
    % (Linux; a dropped base opens the only one listed).
    if ispc
        if inpout
            fprintf('SKIP the refusals: an InpOut DLL is installed\n');
        else
            refused('desc.device "LPT2": the inpout backend', 'inpout', 'LPT2');
            refused('desc.device "LPT2": the inpout backend', 'default', 'LPT2');
        end
    elseif ~isempty(lst)
        fprintf('SKIP the refusals: this system lists a port\n');
    else
        refused('desc.base_addr 0x378: the ppdev backend', 'ppdev', 888);
        refused('desc.base_addr 0x378: the ppdev backend', 'default', 888);
        refused('desc.device "/dev/parport0": the direct backend', 'direct', '/dev/parport0');
    end

    % ---- functionSignatures.json (MATLAB's tab completion) matches the MEX ----
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_parallel": {');
    check(~isempty(k0), 'signatures: a ysp_parallel entry');
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    cmds = unique(cmds, 'stable');   % 'open' has two forms
    check(numel(cmds) == 14, 'signatures: %d commands', numel(cmds));
    for i = 1:numel(cmds)
        if strcmp(cmds{i}, 'open'), continue; end   % would open a port where there is one
        m = error_message(@() ysp_parallel(cmds{i}));
        check(isempty(strfind(m, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
    end
    check(isequal(sig_choices(ent, 'backend'), {'default', 'ppdev', 'direct', 'inpout'}), 'signatures: backend names');
    check(isequal(sig_choices(ent, 'bits'), {'strobe', 'autofeed', 'init', 'select', 'dir'}), 'signatures: control names');

    % ---- an empty 'open': the only port listed (ysp/parallel.h 0.6.0) ----
    if ~strcmp(getenv('YSP_PARALLEL_TEST_PORT'), '1')
        if ispc && inpout
            % with the rule broken, the open would load InpOut and write to
            % a guessed base
            fprintf('SKIP the empty open: an InpOut DLL is installed\n');
        elseif isempty(lst)
            if ispc
                want = 'no parallel port listed: Windows lists no LPT port with an I/O base';
            else
                want = 'no parallel port listed: no /dev/parport<N> that this user can read and write';
            end
            refused(want, 'default');
        else
            fprintf('SKIP the empty open: this system lists a port (YSP_PARALLEL_TEST_PORT=1 opens it)\n');
        end
        fprintf('ysp_parallel %s: the register checks skipped (no YSP_PARALLEL_TEST_PORT=1)\n', v);
        fprintf('PASS (%d checks)\n', YSP_PARALLEL_CHECKS);
        return;
    end
    h = ysp_parallel('open', struct('runtime', 5e-4, 'deadline', 2e-3, 'period', 2e-3));
    closer = onCleanup(@() ysp_parallel('close', h));   %#ok<NASGU>
    in = ysp_parallel('info', h);
    check(any(strcmp(in.backend, {'ppdev', 'inpout'})) && ischar(in.name) && isnumeric(in.base_addr), 'info');
    fprintf('ysp_parallel: opened %s (%s, base 0x%X)\n', in.name, in.backend, in.base_addr);
    s = ysp_parallel('sched', h);
    check(s.runtime > 0 && s.runtime <= s.deadline && s.deadline <= s.period && s.period < 1, ...
        'sched is not in seconds: %g %g %g', s.runtime, s.deadline, s.period);
    check(ischar(s.policy) && ~isempty(s.policy), 'sched policy is a name');
    st = ysp_parallel('status', h);
    check(iscell(st) && all(ismember(st, {'error', 'select', 'paper', 'ack', 'busy'})), 'status is a cell of names');
    c0 = ysp_parallel('control', h);
    check(iscell(c0) && all(ismember(c0, {'strobe', 'autofeed', 'init', 'select', 'dir'})), 'control is a cell of names');
    ysp_parallel('control', h, {'init', 'SELECT'});
    check(isequal(sort(ysp_parallel('control', h)), {'init', 'select'}), 'control reads back');
    ysp_parallel('control', h, 'init');
    ysp_parallel('control', h, {});
    expect_error('ysp_parallel:arg', @() ysp_parallel('control', h, 4));
    expect_error('ysp_parallel:arg', @() ysp_parallel('control', h, {'init', 'ack'}));
    ysp_parallel('control', h, c0);
    expect_error('ysp_parallel:arg', @() ysp_parallel('pulse', h, 0, -1e-3));
    expect_error('ysp_parallel:arg', @() ysp_parallel('pulse', h, 0, Inf));
    expect_error('ysp_parallel:arg', @() ysp_parallel('pulseasync', h, 0, NaN));
    ysp_parallel('pulse', h, 0, 1e-4);
    fprintf('ysp_parallel %s on a port: ok\n', v);
    fprintf('PASS (%d checks)\n', YSP_PARALLEL_CHECKS);
end

function open_or_fail(f)
    % a name in any case reaches the open: it opens, or fails with :open
    try
        h = f();
        ysp_parallel('close', h);
        check(true, '');
    catch e
        check(strcmp(e.identifier, 'ysp_parallel:open'), 'open with a name: %s (%s)', e.identifier, e.message);
    end
end

function refused(prefix, varargin)
    opened = false;
    try
        h = ysp_parallel('open', varargin{:});
        opened = true;
        ysp_parallel('close', h);
    catch e
        % the binding puts "ysp_parallel: " before the header's message
        check(strcmp(e.identifier, 'ysp_parallel:open') && ~isempty(strfind(e.message, prefix)), ...
            'open %s: %s (%s), expected "%s..."', varargin{1}, e.identifier, e.message, prefix);
    end
    check(~opened, 'open %s: opened, expected the refusal "%s"', varargin{1}, prefix);
end

function c = choices(list)
    % "'a', 'b'" to {'a', 'b'}
    c = cellfun(@(t) t{1}, regexp(list, '''([a-z0-9_+]+)''', 'tokens'), 'UniformOutput', false);
end

function c = listed(msg)
    % the names a refusal lists after "one of"
    k = strfind(msg, 'one of');
    c = {};
    if ~isempty(k), c = choices(msg(k(1):end)); end
end

function c = sig_choices(ent, name)
    % the choices of the argument called name in an entry, also inside a
    % union of types
    t = regexp(ent, ['"name": "' name '",\s*"kind": "[a-z]+",\s*"type": [^{}]*?"choices=\{([^}]*)\}"'], 'tokens');
    c = {};
    if ~isempty(t), c = choices(t{1}{1}); end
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

function m = error_message(f)
    m = '';
    try
        f();
    catch e
        m = e.message;
    end
end

function check(ok, fmt, varargin)
    global YSP_PARALLEL_CHECKS %#ok<GVMIS>
    if ~ok
        error('test_mex_parallel:fail', ['FAIL: ' fmt], varargin{:});
    end
    YSP_PARALLEL_CHECKS = YSP_PARALLEL_CHECKS + 1;
end

function expect_error(id, f)
    try
        f();
    catch err
        check(strcmp(err.identifier, id), 'got %s (%s), expected %s', err.identifier, err.message, id);
        return;
    end
    check(false, 'no error, expected %s', id);
end
