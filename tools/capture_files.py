"""File helpers for resumable UWB captures."""

import json
import os
import tempfile


def write_json(path, data):
    """Replace a JSON checkpoint only after its full contents have been written."""
    fd, name = tempfile.mkstemp(dir=path.parent, prefix=path.name + '.')
    try:
        with os.fdopen(fd, 'w') as handle:
            json.dump(data, handle, indent=2)
            handle.write('\n')
            handle.flush()
            os.fsync(handle.fileno())
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)
