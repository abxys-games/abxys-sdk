package main

func systemVolumes() ([]volume, error) {
	return windowsVolumes(func(path string) (string, error) { return path, nil })
}
