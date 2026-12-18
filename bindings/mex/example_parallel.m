% example_parallel.m - ysp_parallel MEX demo (MATLAB / Octave)
%
% Build first:   run build.m   (produces ysp_parallel.<mexext>)
% Then run this script. On Linux see the BACKENDS section of ysp/parallel.h for ppdev access.

code = 42;

ports = ysp_parallel('list');
fprintf('%d parallel port(s) detected\n', numel(ports));
for i = 1:numel(ports)
    fprintf('  %s (backend %s, base 0x%X)\n', ...
            ports(i).name, ports(i).backend, ports(i).base_addr);
end

% No device and no base: the only port listed (ppdev on Linux, inpout on
% Windows); with none or several, ysp_parallel:open names each one found.
% For raw x86 I/O:   h = ysp_parallel('open', 'direct', 888);
% For a specific device: h = ysp_parallel('open', 'ppdev', '/dev/parport1');
% Backend names match without case.
h = ysp_parallel('open');
cleanup = onCleanup(@() ysp_parallel('close', h));   %#ok<NASGU>

ysp_parallel('pulse', h, code, 0.002);     % blocking 2 ms trigger (seconds)
fprintf('sent trigger %d (2 ms blocking pulse)\n', code);

ysp_parallel('pulseasync', h, code, 0.002); % non-blocking; worker drops it
fprintf('queued async trigger %d\n', code);

% The status and control registers are cells of the names that are set.
s = ysp_parallel('status', h);
fprintf('status: {%s}\n', strjoin(s, ', '));
c = ysp_parallel('control', h);
fprintf('control: {%s}\n', strjoin(c, ', '));
