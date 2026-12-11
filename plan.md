# My Plan
I want to make a full-stack windows (eventually cross-platform) application that indexes images on a user's computer and allows different search options (semantic, semantic for text in image, exact text in image, exact image, image semantic) for the images on their computer.
I've built the backend in python already but it's not well designed and I also need to port it to C++ to use it with Flutter. That's what this project is: the polished, production-level backend for the app in C++.


## Baseline
The core files that should be involved are:
- search.cpp (interface)
- model.cpp (runs on its own in background, keeping the models loaded)
- img_watcher.cpp (runs on its own in the background, indexes new images and reindexes edited images, scans files every time it is started up)
- images.db (sqlite db)

## Image Watcher
img_watcher.cpp should run in the background and should be spawned by the frontend. On startup, it scans delegated folders for new images and sends the paths of any new ones to model.cpp. Then it sits paused until a new image file is created, edited, or deleted in one of its delegated directories, where it sends the path to the model and then adds a new database entry using the embedding and other info from the image.

## Search
search.cpp shouldn't be running in the background. It should recieve a search query string from the frontend and start two processes asynchronously:
1. Send any text that should be converted into a semantic embedding to the model to be processed
2. Request database for all images while filtering for exact text matches so it doesn't get uneccesary data back
**THEN**
After both processes finish, go through all of the database results and score each result by comparing the query and image embedding (if semantic search, otherwise just sort by date modified or something for exact text or image search).
**THEN**
Send the resulting sorted list of image paths to the Flutter frontend.

## Model
model.cpp should be spawned from the frontend and keep itself alive in the background, preventing any inefficient recurring model-loading. It should load both RapidOCR and SigLIP2 for image embedding and text extraction. The functions it should expose to the outside world are extractText, getTextEmbedding, getImageEmbedding, and getSha256.
- img_watcher.cpp will call all of those when adding a new image since the database will include all of that information.
- search.cpp will only call getTextEmbedding, getImageEmbedding, and getSha256

## Database
Has:
- id
- path
- width
- height
- file_size
- image_embedding
- text_embedding
- sha256
- date created
- date modified

## Rough Layout
PhotoFinderBackend/
├── CMakeLists.txt
├── CMakePresets.json
├── README.md
├── plan.md
├── .gitignore
├── include/
│   └── photofinder/
│       └── photofinder_api.h          # Move from api/
├── src/
│   ├── ffi/
│   │   └── photofinder_api.cpp
│   ├── app/
│   │   ├── backend_runtime.cpp
│   │   ├── indexing_service.cpp
│   │   └── search_service.cpp
│   ├── lib/
│   │   ├── image_info.h
│   │   ├── image_info.cpp
│   │   ├── image_record.h
│   │   └── search_query.h
│   └── infrastructure/
│       ├── database/
│       │   ├── sqlite_image_repository.h
│       │   └── sqlite_image_repository.cpp
│       ├── filesystem/
│       │   └── image_watcher.cpp
│       └── models/
│           └── model_runtime.cpp
├── assets/
├── tests/
│   ├── unit/
│   └── integration/
└── out/
