function test_mex_color()
%TEST_MEX_COLOR  Key checks of the ysp_color MEX function. Runs in MATLAB and
%   in Octave. Prints PASS, or stops with the error of the first check that
%   failed. Build first (run build.m), then from this directory:
%   test_mex_color. tests/compare/color_ptb.m compares it with
%   Psychtoolbox.

    global YSP_COLOR_CHECKS %#ok<GVMIS>
    YSP_COLOR_CHECKS = 0;
    here = fileparts(mfilename('fullpath'));
    addpath(here);
    [v, hv] = ysp_color('version');
    fprintf('ysp_color %s (ysp/color.h %s)\n', v, hv);
    check(strcmp(v, '2.0.0') && strncmp(hv, '0.4', 3), 'version: the binding''s, then the header''s');
    c = ysp_color('constants');
    check(isequal(sort(fieldnames(c))', {'Channel', 'ColorFlag', 'Gun'}), 'constants: the sets of numeric arrays only');
    check(c.Gun.BLACK == -1 && c.Gun.R == 0 && c.Gun.B == 2 && c.Gun.WHITE == 3, 'constants: Gun');
    check(c.Channel.R == 1 && c.Channel.B == 4 && c.ColorFlag.VIA_DEVICE == 2, 'constants: Channel, ColorFlag');

    % a nominal display with Gaussian spectra, flagged NOMINAL
    nm = (380:780)';
    spd = [0.010 * exp(-0.5 * ((nm - 612) / 14).^2), 0.012 * exp(-0.5 * ((nm - 545) / 24).^2), ...
           0.014 * exp(-0.5 * ((nm - 455) / 12).^2)];
    xy = [0.64 0.33; 0.30 0.60; 0.15 0.06; 0.3127 0.3290];
    readings = [c.Gun.BLACK 0 0 0 0];
    for gun = [c.Gun.R c.Gun.G c.Gun.B]
        for k = 1:8
            readings(end + 1, :) = [gun, k / 8, 0, xy(gun + 1, :)]; %#ok<AGROW>
        end
    end
    Yp = [21.26 71.52 7.22];
    for i = 2:size(readings, 1)
        readings(i, 3) = Yp(readings(i, 1) + 1) * readings(i, 2)^2.2;
    end
    cal = ysp_color('cal_derive', readings, [nm spd], true);
    info = ysp_color('cal_info', cal);
    check(isa(cal, 'uint8') && numel(cal) == 62528, 'calibration bytes');
    check(iscell(info.flags) && isequal(info.flags, {'has_xy', 'has_spectra', 'spectra_nominal'}) && ...
          ~isempty(strfind(info.describe, 'datasheet')), 'nominal spectra flagged (a cell of names)'); %#ok<STREMP>
    check(size(info.lut, 1) == 4096 && info.lut(1, 1) == 0 && info.lut(end, 1) == 1, 'CLUT');

    h = ysp_color('open', struct('cal', cal, 'background', [0.5 0.5 0.5]));
    check(~isempty(strfind(ysp_color('describe', h), 'relative to the display')), 'describe names the D65 choice');

    % round trips through every space
    names = {'rgb', 'device', 'xyz', 'xyy', 'cielab', 'cielch', 'cieluv', 'cielchuv', 'oklab', 'oklch', ...
             'srgb', 'display_p3', 'rec2020', 'lms', 'cone', 'dkl', 'dkl_cart', 'mb'};
    RGB = [0.1 0.2 0.3; 0.9 0.5 0.05; 0.5 0.5 0.5; 0.33 0.71 0.66];
    for i = 1:numel(names)
        X = ysp_color('convert', h, 'rgb', names{i}, RGB);
        [back, g] = ysp_color('to_rgb', h, names{i}, X);
        check(max(abs(back(:) - RGB(:))) < 1e-12, 'round trip through %s', names{i});
        check(all(g.in), 'in gamut through %s', names{i});
    end

    % a DKL direction, its gamut and the largest contrast
    check(isequal(sort(ysp_color('info', h).can), sort({'rgb', 'xyz', 'lms', 'bg'})), 'info.can: a cell of names');
    k = ysp_color('max_scale', h, 'dkl', [0 90 1], true);
    check(ysp_color('max_scale', h, 'DKL', [0 90 1], false) <= k, 'symmetric false; a name in any case');
    [~, g] = ysp_color('to_dir', h, 'dkl', [0 90 0.999 * k; 0 90 1.01 * k]);
    check(g.in(1) && ~g.in(2) && g.distance(2) > 0, 'max_scale is the gamut edge');
    check(g.below(1) == 0 && g.above(1) == 0 && bitor(g.below(2), g.above(2)) > 0 && ...
          bitor(g.below(2), g.above(2)) <= c.Channel.R + c.Channel.G + c.Channel.B, ...
          'below and above: numbers of Channel bits');
    r = ysp_color('ring', h, 'dkl', 0, 8, true);
    check(abs(r(3) - k) < 1e-15 && abs(r(1) - r(5)) < 1e-12, 'ring');
    [m, g] = ysp_color('map', h, 'oklch', [0.7 0.3 150], 'Chroma_OKLCH');
    [~, g2] = ysp_color('to_rgb', h, 'rgb', m);
    check(~g.in && g.kept > 0 && g.kept < 1 && g2.in, 'map');
    [~, ~, fl] = ysp_color('convert', h, 'xyz', 'lms', [30 30 30; 0 0 0]);
    check(bitand(fl(1), c.ColorFlag.VIA_DEVICE) ~= 0, 'convert flags: numbers of ColorFlag bits');

    % names only: a number, an old spelling or an unknown name is refused
    expect_error('ysp_color:arg', @() ysp_color('to_rgb', h, 16, [0 90 0.1]));
    expect_error('ysp_color:arg', @() ysp_color('to_rgb', h, 'display-p3', [0.5 0.5 0.5]));
    expect_error('ysp_color:arg', @() ysp_color('to_rgb', h, 'dkl-cart', [0 0.1 0]));
    expect_error('ysp_color:arg', @() ysp_color('ring', h, 1, 0, 8));
    expect_error('ysp_color:arg', @() ysp_color('ring', h, '', 0, 8));
    expect_error('ysp_color:arg', @() ysp_color('map', h, 'oklch', [0.7 0.3 150], 1));
    expect_error('ysp_color:arg', @() ysp_color('map', h, 'oklch', [0.7 0.3 150], ''));
    expect_error('ysp_color:arg', @() ysp_color('max_scale', h, 'dkl', [0 90 1], 'symmetric'));
    expect_error('ysp_color:arg', @() ysp_color('ring', h, 'dkl', 0, 8, 'one'));
    expect_error('ysp_color:arg', @() ysp_color('open', struct('cal', cal, 'cones', 1)));
    expect_error('ysp_color:arg', @() ysp_color('open', struct('cal', cal, 'adapt', 0)));
    expect_error('ysp_color:arg', @() ysp_color('lum_stated', [0.7 0.3 0], 0));
    hb = ysp_color('open', struct('cal', cal, 'background', [0.5 0.5 0.5], 'adapt', 'Bradford', 'cones', 'SS10'));
    check(ysp_color('info', hb).id ~= ysp_color('info', h).id, 'adapt and cones by name in any case');
    ysp_color('close', hb);

    % refusals carry their id
    lumo = ysp_color('cal_derive', [-1 0 0.2 0 0; 0 1 20 0 0; 1 1 60 0 0; 2 1 8 0 0]);
    h2 = ysp_color('open', struct('cal', lumo, 'background', [0.5 0.5 0.5]));
    expect_error('ysp_color:refused', @() ysp_color('to_rgb', h2, 'cielab', [50 0 0]));
    expect_error('ysp_color:refused', @() ysp_color('to_rgb', h2, 'dkl', [0 90 0.1]));
    expect_error('ysp_color:arg', @() ysp_color('to_rgb', h2, 'lab', [50 0 0]));
    expect_error('ysp_color:range', @() ysp_color('to_rgb', h2, 'device', [1.5 0 0]));
    Y = ysp_color('convert', h2, 'device', 'rgb', [0.5 0.5 0.5; 1.5 0 0]);
    check(all(isnan(Y(2, :))) && ~any(isnan(Y(1, :))), 'a row out of range is NaN in a batch');
    ysp_color('close', h2);

    % a participant's luminance from one null of a synthetic observer
    w = [0.75 0.30 0];
    M = ysp_color('info', h).rgb_to_lms;
    u = [0.08 -0.06 0.01]'; v = [0.03 0.03 0.03]';
    t = -(w * M * u) / (w * M * v);
    d = (u + t * v)';
    expect_error('ysp_color:arg', @() ysp_color('lum_derive', [0.5 + d, 0.5 - d], cal, struct('method', 1)));
    lum = ysp_color('lum_derive', [0.5 + d, 0.5 - d], cal, struct('participant', 'P01', 'method', 'HFP'));
    li = ysp_color('lum_info', lum);
    check(iscell(li.flags) && isempty(li.flags), 'lum_info.flags: an empty cell');
    check(isequal(ysp_color('lum_info', ysp_color('lum_stated', [0.7 0.3 0], 'ss10')).flags, {'stated'}), ...
          'lum_info.flags: stated');
    check(max(abs(li.w / norm(li.w) - w / norm(w))) < 1e-9, 'luminance fit');
    h3 = ysp_color('open', struct('cal', cal, 'background', [0.5 0.5 0.5], 'lum', lum));
    lm = ysp_color('to_dir', h3, 'dkl_cart', [0 0.1 0]);
    check(abs(w * M * lm') < 1e-12 * norm(M * lm'), 'the L-M axis is isoluminant for the participant');
    [a, b] = ysp_color('lum_pair', h3, 0, 10, 0.05);
    check(max(abs((a - 0.5) + (b - 0.5))) < 1e-15, 'lum_pair');
    ysp_color('close', h3);

    codes = ysp_color('output_code', cal, [0 0.5 1; -1 2 0.25]);
    check(isequal(codes(1, [1 3]), [0 255]) && isequal(codes(2, 1:2), [0 255]), 'output_code');
    check_signatures(here, h);
    ysp_color('close', h);
    test_michelson();
    expect_error('ysp_color:handle', @() ysp_color('describe', h));
    fprintf('PASS (%d checks)\n', YSP_COLOR_CHECKS);
end

function check_signatures(here, h)
    % functionSignatures.json (MATLAB's tab completion) matches the MEX
    txt = fileread(fullfile(here, 'functionSignatures.json'));
    jsondecode(txt);   % parses
    k0 = strfind(txt, '"ysp_color": {');
    check(~isempty(k0), 'signatures: a ysp_color entry');
    ent = entry(txt, k0(1));
    tok = regexp(ent, '"name": "command",\s*"kind": "required",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"', 'tokens');
    cmds = {};
    for i = 1:numel(tok), cmds = [cmds, choices(tok{i}{1})]; end %#ok<AGROW>
    check(numel(cmds) == 23 && numel(unique(cmds)) == numel(cmds), 'signatures: %d commands', numel(cmds));
    for i = 1:numel(cmds)
        try
            ysp_color(cmds{i});
        catch e
            check(isempty(strfind(e.message, 'unknown command')), 'signatures: %s is a command', cmds{i}); %#ok<STREMP>
        end
    end
    % each enum argument's choices are the names the MEX takes: its refusal lists them
    args = {'space', @() ysp_color('to_rgb', h, 'x', [0 0 0]); ...
            'method', @() ysp_color('map', h, 'rgb', [0 0 0], 'x'); ...
            'plane', @() ysp_color('ring', h, 'x', 0, 8); ...
            'cones', @() ysp_color('lum_stated', [0.7 0.3 0], 'x')};
    for i = 1:size(args, 1)
        msg = '';
        try, args{i, 2}(); catch e, msg = e.message; end
        tk = regexp(ent, ['"name": "' args{i, 1} '",\s*"kind": "[a-z]+",\s*"type": \[\s*"char",\s*"choices=\{([^}]*)\}"'], 'tokens');
        check(~isempty(tk), 'signatures: %s has choices', args{i, 1});
        for j = 1:numel(tk)
            check(isequal(choices(tk{j}{1}), choices(msg(strfind(msg, 'one of'):end))), 'signatures: %s (%s)', args{i, 1}, msg);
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

function test_michelson()
    % ysp/color.h v0.4.0: a Michelson contrast in light as ysp/gfx.h's
    % contrast, and the codes. A display at 100 cd/m2 with a black of 0.5
    % cd/m2, luminance readings only.
    rd = [-1 0 0.5 0 0];   % -1: Gun BLACK
    for gun = 0:2
        for k = 1:16
            rd(end + 1, :) = [gun, k / 16, 0.5 + 33 * (k / 16)^2.2, 0, 0]; %#ok<AGROW>
        end
    end
    cal = ysp_color('cal_derive', rd);
    h = ysp_color('open', struct('cal', cal, 'background', [0.5 0.5 0.5]));
    ybg = 0.5 + 0.5 * 3 * 33;
    sh = ysp_color('michelson', h, 0.05);
    check(isstruct(sh) && sh.gamut.in && abs(sh.Y_bg - ybg) < 1e-4, 'michelson: background light');
    check(abs(sh.gain - (ybg - 0.5) / ybg) < 1e-6, 'michelson: gain');
    check(abs(sh.scene - 0.05 / sh.gain) < 1e-15, 'michelson: scene');
    check(abs(sh.shown - (sh.Y_peak - sh.Y_trough) / (sh.Y_peak + sh.Y_trough)) < 1e-15, 'michelson: shown');
    check(abs(sh.shown - 0.05) < 0.007 && sh.peak(1) > sh.trough(1) && isequal(size(sh.trough), [1 3]), ...
          'michelson: codes');
    % the codes are output_code's for bg +- scene bg
    pk = ysp_color('output_code', cal, 0.5 + sh.scene * [0.5 0.5 0.5; -0.5 -0.5 -0.5]);
    check(isequal(pk(1, :), sh.peak) && isequal(pk(2, :), sh.trough), 'michelson: codes against output_code');
    % dir [0 0 0] and bits 8 are the defaults
    check(isequal(ysp_color('michelson', h, 0.05, [0 0 0], 8), sh), 'michelson: defaults');
    % past the gamut: not clipped, reported; the clamped codes show the edge
    past = ysp_color('michelson', h, sh.max * 1.5);
    check(~past.gamut.in && isequal(past.peak, [255 255 255]) && isequal(past.trough, [0 0 0]), ...
          'michelson: past the gamut');
    check(abs(past.scene - 1.5) < 1e-12 && abs(past.shown - sh.max) < 1e-12, 'michelson: the gamut edge');
    % 0 shows 0; 16 bits; the opposite phase
    check(ysp_color('michelson', h, 0).shown == 0, 'michelson: zero');
    s16 = ysp_color('michelson', h, 0.05, [], 16);
    check(s16.peak(1) > 255, 'michelson: 16 bits');
    neg = ysp_color('michelson', h, -0.05);
    check(neg.shown == -sh.shown && isequal(neg.peak, sh.trough), 'michelson: opposite phase');
    % a colored dir, and an isoluminant one refused
    red = ysp_color('michelson', h, 0.02, [0.2 0 0]);
    check(red.peak(2) == red.trough(2) && red.gain < sh.gain, 'michelson: colored dir');
    expect_error('ysp_color:range', @() ysp_color('michelson', h, 0.02, [1 -1 0]));
    expect_error('ysp_color:arg', @() ysp_color('michelson', h, 0.02, [], 7));
    expect_error('ysp_color:arg', @() ysp_color('michelson', h, NaN));
    expect_error('ysp_color:arg', @() ysp_color('michelson', h, 0.02, [1 0]));
    ysp_color('close', h);
end

function check(cond, msg, varargin)
    global YSP_COLOR_CHECKS %#ok<GVMIS>
    YSP_COLOR_CHECKS = YSP_COLOR_CHECKS + 1;
    if ~cond
        error('test_mex_color:fail', ['FAIL: ' msg], varargin{:});
    end
end

function expect_error(id, f)
    global YSP_COLOR_CHECKS %#ok<GVMIS>
    YSP_COLOR_CHECKS = YSP_COLOR_CHECKS + 1;
    try
        f();
    catch e
        if ~strcmp(e.identifier, id)
            error('test_mex_color:fail', 'FAIL: expected %s, got %s: %s', id, e.identifier, e.message);
        end
        return;
    end
    error('test_mex_color:fail', 'FAIL: expected %s, nothing was raised', id);
end
